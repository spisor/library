/**
 * @file
 * What a session of two layers does while its windows stay open: a layer that crashes for ever, one nobody has to have,
 * one that hangs, a machine that slept, a plugin installed or updated meanwhile, and an application closed during a
 * repair. Each is judged by what the application is answered through the front door, long answers included, and by what
 * its window is told.
 */

#include "session/session_world.h"
#include "alive_stamp.h"
#include "cache_folders.h"
#include "cache_marker.h"
#include "directory_listing.h"
#include "layer_look.h"
#include "process_alive.h"
#include "sha256_file.h"
#include "record_head.h"
#include "session_list.h"
#include "thread.h"
#include "spisor/lock.h"

#include <math.h>

#if defined(_WIN32)
#include <process.h>
#define current_process_id() _getpid()
#else
#include <signal.h>
#include <sys/select.h>
#include <unistd.h>
#define current_process_id() getpid()
#endif

#define THIRD_PROVIDER "numbers-third"
#define THIRD_LANGUAGE "fixture-three"
#define ONLY_CONSUMER "[\"" CONSUMER "\"]"
#define WITH_OWN "[\"" CONSUMER "\", \"" OWN_PROVIDER "\"]"
#define EVERY_PLUGIN "[\"" CONSUMER "\", \"" OWN_PROVIDER "\", \"" PROVIDER "\"]"
/** The most starts of a crashing layer: the session's own and the repairs a layer gets. */
#define MOST_STARTS 4
#define CRASHING_MILLISECONDS 45000
/** What the waits of nearly every case are divided by, as they only bound how long it takes. */
#define HURRY "2.5"
/** How long a layer that crashes for ever is looked at: until it was given up, and as long again. */
#define CRASHES_MILLISECONDS 24000
/** Longer than the longest wait between two starts, hurried. */
#define QUIET_MILLISECONDS 6000
/** Longer than a front door that ends at each of its starts takes to be given up in these tests. */
#define HALF_WRITTEN_MILLISECONDS 12000
#define LOADER_SETTINGS "homes/" APPLICATION_ID "/config/settings.json"
/** Well before a launch goes on without what it waits for. */
#define INTERRUPTED_AFTER_MILLISECONDS 2500
#define NEW_SESSIONS 3
#define EARLY_ENDS 3
#define MOST_HUNG 16
#define HANGING_FOR "300000"
/** The 10 seconds a layer may take, once whatever the number of those that hang, and what opening takes beside it. */
#define HANGING_OPEN_MILLISECONDS 16000
/** Well below the rest of a hang, so what is gone within it was ended. */
#define HUNG_ALLOWANCE 15000
/** Longer than the stamp of a layer that was ready with a hurried runtime holds. */
#define UNHEARD_MILLISECONDS 9000
/** Longer than the stamp of any layer holds, and far shorter than one may take to start. */
#define UNHEARD_START_MILLISECONDS 20000
/** Time for a second window to meet a front door that starts, within what both wait for it. */
#define LONG_START "4000"
/** The pauses before the third and the fourth start of a layer, 2 and 8 seconds, hurried. */
#define PAUSES_MILLISECONDS 4000
/** Longer than windows take to end a front door they do not hear, from when it was ready. */
#define SERVES_CHECKING_MILLISECONDS (UNHEARD_MILLISECONDS + 6000)
/** A launch has it once for each layer, so it is long enough to start a front door anew on a busy machine. */
#define SHORT_WAIT "3000"
#define SHORT_WAIT_MILLISECONDS 3000
#define LEAVING_TRIES 5
#define LEAVES_WITHIN "2500"
/** Longer than a launch gives a layer that may be waking, and below what one that leaves is given. */
#define LEAVES_LATE "5000"
/** So long that a launch after one that was interrupted would still cut it off within the time of a waking layer. */
#define LEAVES_LAST "8000"
/** What a window says after a second of waiting for a layer that leaves. */
#define STILL_ENDING "waiting for " PROVIDER " of " LOADER_ID " to end"
#define SAID_WITHIN 5000
#define READ_FILE "read.bin"
#define READ_FILE_SIZE (16L * 1024 * 1024)
/** Long enough for a front door to begin its check for updates. */
#define CHECKING_MILLISECONDS 1500
/** Above how often a front door looks for its holders. */
#define ENDS_CHECKING_MILLISECONDS 4000
/** Longer than a layer that leaves is given. */
#define LONG_AWAY "12000"
/** The 10 seconds a layer that leaves is given, for two that hang at once, and what closing takes beside them. */
#define BOTH_HUNG_MILLISECONDS 16000
/** Below the 10 seconds a layer that leaves is given. */
#define ORDINARY_CLOSE_MILLISECONDS 5000
#define HOUR_MILLISECONDS 3600000.0
#define INTERRUPTED_CODE 130
/** Within it a window is open, whatever ends meanwhile, on a busy machine too; below the 20 seconds two layers may take. */
#define OPENING_MILLISECONDS 15000
/** The same right after the last window closed, whose front door first finds out that nobody holds it, every 5 seconds. */
#define REOPENING_MILLISECONDS (OPENING_MILLISECONDS + 5000)
/** What a window is told of a layer that stays away. */
#define GIVEN_UP "until every window"
#define HANGING_MILLISECONDS 45000
#define SLEEP_MILLISECONDS 22000
/** Within it an open window notes that a layer ended, whose second pause is longer. */
#define NOTED_MILLISECONDS 1500
#define LONG_RUN_MILLISECONDS (11 * 60 * 1000.0)
#define FAILURE_MILLISECONDS 3000
#define CLOSE_MILLISECONDS 2000

static void tell_plugin(const host_world *world, const char *plugin, const char *kind, const char *value) {
    char name[256];
    snprintf(name, sizeof name, "activations.txt.%s.%s", plugin, kind);
    write_in(world->base.root, name, value);
}

static void stop_telling(const host_world *world, const char *plugin, const char *kind) {
    char name[256];
    snprintf(name, sizeof name, "activations.txt.%s.%s", plugin, kind);
    char *path = runtime_joined(world->base.root, name);
    CHECK(remove(path) == 0);
    spisor_memory_release(path);
}

static size_t starts_of(const host_world *world, const char *plugin) {
    char name[256];
    snprintf(name, sizeof name, "activations.txt.%s.count", plugin);
    char *path = runtime_joined(world->base.root, name);
    char *text = read_text_file(path);
    size_t starts = strlen(text);
    spisor_memory_release(text);
    spisor_memory_release(path);
    return starts;
}

static size_t times_in(const char *text, const char *part) {
    size_t times = 0;
    for (const char *at = strstr(text, part); at != NULL; at = strstr(at + 1, part)) {
        times++;
    }
    return times;
}

/** Expects what the window was told so far to name part exactly as often as said. */
static void expect_told(const window *opened, const char *part, size_t times, const char *label) {
    char *told = read_text_file(opened->launcher.err_path);
    if (times_in(told, part) != times) {
        fprintf(stderr, "%s: expected \"%s\" %u times in \"%s\"\n", label, part, (unsigned)times, told);
        check_failures++;
    }
    spisor_memory_release(told);
}

static int is_reachable(void) {
    char text[64];
    return is_answered(text, sizeof text);
}

/** Whether it answers before milliseconds are over, as it may be starting again to go on without a layer given up. */
static int is_reachable_within(double milliseconds) {
    double since = runtime_now_milliseconds();
    while (!is_reachable()) {
        if (runtime_now_milliseconds() - since > milliseconds) {
            return 0;
        }
        runtime_pause_milliseconds(50);
    }
    return 1;
}

/** Opens a window, which its front door has to answer whatever it answers. */
static void open_reachable(host_world *world, window *opened, const char *tag) {
    double since = runtime_now_milliseconds();
    start_window(world, opened, tag);
    CHECK(has_application(world, opened, since));
    CHECK(is_reachable());
}

/** Expects no socket nor its lock left in the session's wire folder, once none of its layers runs. */
static void expect_no_socket_left(const host_world *world) {
    spisor_directory_listing listing;
    char *folder = runtime_joined(world->base.state, "wire");
    CHECK(spisor_list_directory(folder, &listing) != SPISOR_OUT_OF_MEMORY);
    for (size_t index = 0; index < listing.count; index++) {
        if (strstr(listing.entries[index].name, ".sock") != NULL) {
            fprintf(stderr, "%s was left behind\n", listing.entries[index].name);
            check_failures++;
        }
    }
    spisor_free_directory_listing(&listing);
    spisor_memory_release(folder);
}

static int awaits(int (*condition)(const host_world *), const host_world *world, double milliseconds) {
    double since = runtime_now_milliseconds();
    while (!condition(world)) {
        if (runtime_now_milliseconds() - since > milliseconds) {
            return 0;
        }
        runtime_pause_milliseconds(50);
    }
    return 1;
}

/** The version of plugin the layer of identity runs, freed. */
static char *version_run(const host_world *world, const char *identity, const char *plugin) {
    char name[256];
    snprintf(name, sizeof name, "processes/%s.ready.json", identity);
    cJSON *record = json_in(world->base.state, name);
    const cJSON *session = cJSON_GetObjectItemCaseSensitive(record, "session");
    const cJSON *plugins = cJSON_GetObjectItemCaseSensitive(cJSON_GetObjectItemCaseSensitive(session, "run"), "plugins");
    char *version = copy_text(text_at(plugins, plugin) == NULL ? "" : text_at(plugins, plugin));
    cJSON_Delete(record);
    return version;
}

static void expect_version(const host_world *world, const char *identity, const char *plugin, const char *version) {
    char *run = version_run(world, identity, plugin);
    check_text(run, version, plugin);
    spisor_memory_release(run);
}

/** A provider in a language the session has no layer of is installed: windows go on opening, and it comes in later. */
static void a_layer_installed_while_a_window_is_open_waits_until_all_are_closed(void) {
    host_world world;
    window windows[4];
    long process = 0;
    char text[64];
    const char *extra[] = {"--plugin", PROVIDER, NULL};
    install_session_world_requiring(&world, "installed", WITH_OWN);
    open_reachable(&world, &windows[0], "one");
    long front = layer_pid(&world, LOADER_ID);
    CHECK(world_install(&world, extra, world.bin) == 0);
    socket_handle running = asks("6000 own\n");
    open_reachable(&world, &windows[1], "two");
    open_reachable(&world, &windows[2], "three");
    CHECK(hears(running, text, sizeof text) && strncmp(text, "12000 ", 6) == 0);
    CHECK(layer_pid(&world, LOADER_ID) == front);
    CHECK(!is_doubled("21 other\n", &process));
    expect_told(&windows[1], PROVIDER, 1, "the second window names the plugin that waits");
    expect_told(&windows[1], "every window", 1, "and what brings it in");
    expect_told(&windows[2], PROVIDER, 1, "the third window too");
    for (size_t index = 0; index < 3; index++) {
        close_window(&world, &windows[index]);
    }
    expect_session_ended(&world, front, layer_pid(&world, PROVIDER_IDENTITY));
    open_reachable(&world, &windows[3], "four");
    CHECK(is_doubled("21 other\n", &process));
    expect_told(&windows[3], PROVIDER, 0, "nothing waits any more");
    close_window(&world, &windows[3]);
    end_world(&world);
}

/** The last window is closed and one opened at once, which joins what still runs: what was installed is there. */
static void a_layer_installed_comes_in_though_the_session_still_runs(void) {
    host_world world;
    window windows[2];
    long process = 0;
    const char *extra[] = {"--plugin", PROVIDER, NULL};
    install_session_world_requiring(&world, "installed-soon", WITH_OWN);
    open_reachable(&world, &windows[0], "one");
    long front = layer_pid(&world, LOADER_ID);
    CHECK(world_install(&world, extra, world.bin) == 0);
    close_window(&world, &windows[0]);
    CHECK(is_met_running(front));
    open_reachable(&world, &windows[1], "two");
    CHECK(is_doubled("21 other\n", &process));
    expect_told(&windows[1], PROVIDER, 0, "nothing waits any more");
    CHECK(gone_within(front, STOP_ALLOWANCE));
    close_window(&world, &windows[1]);
    end_world(&world);
}

static int awaits_told(const window *opened, const char *part, double milliseconds) {
    double since = runtime_now_milliseconds();
    int told = 0;
    while (!told && runtime_now_milliseconds() - since < milliseconds) {
        char *text = read_text_file(opened->launcher.err_path);
        told = times_in(text, part) > 0;
        spisor_memory_release(text);
        runtime_pause_milliseconds(50);
    }
    return told;
}

/** A provider given up and mended, with the last window closed and one opened at once. */
static void a_mended_layer_comes_in_though_the_session_still_runs(void) {
    host_world world;
    window windows[2];
    long process = 0;
    install_session_world_requiring(&world, "mended-soon", EVERY_PLUGIN);
    open_reachable(&world, &windows[0], "one");
    tell_plugin(&world, PROVIDER, "die", "0");
    kill_pid(layer_pid(&world, PROVIDER_IDENTITY));
    CHECK(awaits_told(&windows[0], GIVEN_UP, CRASHING_MILLISECONDS));
    expect_told(&windows[0], PROVIDER, 1, "the window names what ended");
    stop_telling(&world, PROVIDER, "die");
    long front = layer_pid(&world, LOADER_ID);
    close_window(&world, &windows[0]);
    CHECK(is_met_running(front));
    open_reachable(&world, &windows[1], "two");
    CHECK(is_doubled("21 other\n", &process));
    expect_told(&windows[1], PROVIDER, 0, "it is back");
    close_window(&world, &windows[1]);
    end_world(&world);
}

static void a_new_front_door_brings_in_what_was_installed_while_windows_are_open(void) {
    host_world world;
    window windows[2];
    const char *extra[] = {"--plugin", PROVIDER, NULL};
    install_session_world_requiring(&world, "installed-front", ONLY_CONSUMER);
    open_reachable(&world, &windows[0], "one");
    CHECK(world_install(&world, extra, world.bin) == 0);
    open_reachable(&world, &windows[1], "two");
    kill_pid(layer_pid(&world, LOADER_ID));
    CHECK(repaired_after() >= 0);
    close_window(&world, &windows[1]);
    close_window(&world, &windows[0]);
    end_world(&world);
}

/** The window that repairs opened before the provider was installed, and the one that knew of it is closed. */
static void a_window_brings_in_a_layer_only_a_closed_one_knew(void) {
    host_world world;
    window windows[2];
    const char *extra[] = {"--plugin", PROVIDER, NULL};
    install_session_world_requiring(&world, "installed-unknown", ONLY_CONSUMER);
    open_reachable(&world, &windows[0], "one");
    CHECK(world_install(&world, extra, world.bin) == 0);
    open_reachable(&world, &windows[1], "two");
    close_window(&world, &windows[1]);
    kill_pid(layer_pid(&world, LOADER_ID));
    CHECK(repaired_after() >= 0);
    close_window(&world, &windows[0]);
    end_world(&world);
}

/** The provider ends its process after milliseconds, each time: it is given up, once said, and the rest goes on. */
static void a_layer_that_crashes_for_ever_is_given_up(const char *milliseconds, const char *label) {
    host_world world;
    window windows[3];
    long process = 0;
    int asked = 0;
    int unanswered = 0;
    int unanswered_late = 0;
    install_session_world(&world, label);
    open_window(&world, &windows[0], "one");
    open_window(&world, &windows[1], "two");
    tell_plugin(&world, PROVIDER, "crash", milliseconds);
    kill_pid(layer_pid(&world, PROVIDER_IDENTITY));
    double since = runtime_now_milliseconds();
    while (runtime_now_milliseconds() - since < CRASHES_MILLISECONDS) {
        int missed = !is_reachable();
        asked++;
        unanswered += missed;
        unanswered_late += missed && runtime_now_milliseconds() - since > CRASHES_MILLISECONDS / 2;
        runtime_pause_milliseconds(50);
    }
    size_t starts = starts_of(&world, PROVIDER);
    printf("a provider crashing %s ms after each start: %u starts, %d of %d asks not answered\n", milliseconds,
           (unsigned)starts, unanswered, asked);
    CHECK(starts <= MOST_STARTS);
    CHECK(unanswered * 10 < asked);
    CHECK(unanswered_late == 0);
    expect_told(&windows[0], PROVIDER, 1, "the first window names what stays away");
    expect_told(&windows[1], PROVIDER, 1, "the second window too");
    open_reachable(&world, &windows[2], "three");
    expect_told(&windows[2], PROVIDER, 1, "a window opened later too");
    CHECK(starts_of(&world, PROVIDER) == starts);
    stop_telling(&world, PROVIDER, "crash");
    long front = layer_pid(&world, LOADER_ID);
    for (size_t index = 0; index < 3; index++) {
        close_window(&world, &windows[index]);
    }
    expect_session_ended(&world, front, layer_pid(&world, PROVIDER_IDENTITY));
    expect_no_socket_left(&world);
    open_window(&world, &windows[0], "again");
    CHECK(reaches_the_provider(&process));
    close_window(&world, &windows[0]);
    end_world(&world);
}

/** Whether the front door that runs has said that it is ready, which it does a moment after it answers. */
static int is_front_door_ready(const host_world *world) {
    cJSON *record = json_in(world->base.state, "processes/" LOADER_ID ".ready.json");
    const cJSON *pid = cJSON_GetObjectItemCaseSensitive(record, "pid");
    int is_ready = cJSON_IsNumber(pid) && (long)pid->valuedouble == layer_pid(world, LOADER_ID) &&
                   !cJSON_HasObjectItem(record, "planned");
    cJSON_Delete(record);
    return is_ready;
}

/** Until the repair is over, so that what ends next is not started by it once more, uncounted. */
static void end_provider_and_await_repair(const host_world *world) {
    long ended = layer_pid(world, PROVIDER_IDENTITY);
    kill_pid(ended);
    CHECK(gone_within(ended, STOP_ALLOWANCE));
    CHECK(repaired_after() >= 0);
    double since = runtime_now_milliseconds();
    while (!is_front_door_ready(world) && runtime_now_milliseconds() - since < REPAIR_MILLISECONDS) {
        runtime_pause_milliseconds(20);
    }
    CHECK(is_front_door_ready(world));
}

/** Writes what the session's records hold, for one that was to tell the window of plugin and did not. */
static void tell_session_unless_told(const host_world *world, const window *opened, const char *plugin) {
    static const char *const files[] = {"wire/" LOADER_ID ".json", "processes/" LOADER_ID ".ready.json",
                                        "processes/" PROVIDER_IDENTITY ".ready.json",
                                        "processes/" PROVIDER_IDENTITY ".json"};
    char *told = read_text_file(opened->launcher.err_path);
    int is_told = times_in(told, plugin) > 0;
    spisor_memory_release(told);
    if (is_told) {
        return;
    }
    fprintf(stderr, "not told of %s: the window opened after %.0f ms, now %.0f, activated %u times\n", plugin,
            opened->started_after, runtime_now_milliseconds(), (unsigned)starts_of(world, plugin));
    for (size_t index = 0; index < sizeof files / sizeof *files; index++) {
        char *path = runtime_joined(world->base.state, files[index]);
        char *text = read_text_file(path);
        fprintf(stderr, "%s: %s\n", files[index], text);
        spisor_memory_release(text);
        spisor_memory_release(path);
    }
}

/** A second end pauses the provider, and a window opened meanwhile is told so, but one after a long good run is a first. */
static void a_window_opened_while_a_layer_is_paused_is_told(void) {
    host_world world;
    window windows[3];
    session_hurry = NULL;
    install_session_world(&world, "paused");
    session_hurry = HURRY;
    open_window(&world, &windows[0], "one");
    end_provider_and_await_repair(&world);
    long ended = layer_pid(&world, PROVIDER_IDENTITY);
    kill_pid(ended);
    CHECK(gone_within(ended, STOP_ALLOWANCE));
    open_reachable(&world, &windows[1], "two");
    tell_session_unless_told(&world, &windows[1], PROVIDER);
    expect_told(&windows[1], PROVIDER, 1, "the window names the plugin that is paused");
    expect_told(&windows[1], "started again", 1, "and when it is tried again");
    expect_told(&windows[1], "ended 2 times", 1, "and why");
    expect_told(&windows[1], "used once it ran for 5 seconds", 1, "and when it is relied on");
    cJSON *started = application_start(&world, "two");
    expect_contains(text_at(started, "launchNote"), "ended 2 times", "its application is handed the same, to show inside");
    cJSON_Delete(started);
    expect_told(&windows[0], PROVIDER, 0, "a window that only waits is told nothing");
    CHECK(repaired_after() >= 0);
    cJSON *record = json_in(world.base.state, "processes/" PROVIDER_IDENTITY ".ready.json");
    cJSON *published = cJSON_GetObjectItemCaseSensitive(record, "publishedAt");
    cJSON_SetNumberValue(published, cJSON_GetNumberValue(published) - LONG_RUN_MILLISECONDS);
    char *text = cJSON_PrintUnformatted(record);
    write_in(world.base.state, "processes/" PROVIDER_IDENTITY ".ready.json", text);
    end_provider_and_await_repair(&world);
    open_window(&world, &windows[2], "three");
    expect_told(&windows[2], PROVIDER, 0, "nothing is paused after a first end");
    kill_pid(layer_pid(&world, PROVIDER_IDENTITY));
    runtime_pause_milliseconds(NOTED_MILLISECONDS);
    for (size_t index = 0; index < 3; index++) {
        close_window(&world, &windows[index]);
    }
    cJSON_free(text);
    cJSON_Delete(record);
    expect_session_ended(&world, layer_pid(&world, LOADER_ID), layer_pid(&world, PROVIDER_IDENTITY));
    expect_no_socket_left(&world);
    finish_world(&world);
}

/** No layer lives for a moment, a window opens in it, and that again and again: the provider's ends are counted on. */
static void ends_are_counted_though_no_layer_lives(void) {
    host_world world;
    window first;
    window others[MOST_STARTS + 2];
    char tag[32];
    install_session_world(&world, "empty");
    open_window(&world, &first, "one");
    for (int index = 0; index < MOST_STARTS + 2; index++) {
        long front = layer_pid(&world, LOADER_ID);
        long provider = layer_pid(&world, PROVIDER_IDENTITY);
        kill_pid(front);
        kill_pid(provider);
        snprintf(tag, sizeof tag, "other-%d", index);
        open_reachable(&world, &others[index], tag);
    }
    size_t starts = starts_of(&world, PROVIDER);
    printf("a provider ended %d times with no layer left: %u starts\n", MOST_STARTS + 2, (unsigned)starts);
    CHECK(starts <= MOST_STARTS);
    for (int index = 0; index < MOST_STARTS + 2; index++) {
        close_window(&world, &others[index]);
    }
    close_window(&world, &first);
    end_world(&world);
}

/** The provider once it started more often than starts; 0 when none does for as long as a pause may take. */
static long await_provider_after(const host_world *world, size_t starts) {
    double since = runtime_now_milliseconds();
    while (runtime_now_milliseconds() - since < REPAIR_MILLISECONDS) {
        if (starts_of(world, PROVIDER) > starts) {
            return layer_pid(world, PROVIDER_IDENTITY);
        }
        runtime_pause_milliseconds(5);
    }
    return 0;
}

/** The front door takes its time to start, so the provider ends, and a window opens, while none is connected to it. */
static void ends_are_counted_while_the_front_door_starts(void) {
    host_world world;
    window first;
    window others[MOST_STARTS + 2];
    char tag[32];
    install_session_world(&world, "starting");
    open_window(&world, &first, "one");
    tell_plugin(&world, CONSUMER, "slow", "2000");
    size_t starts = starts_of(&world, PROVIDER);
    long provider = layer_pid(&world, PROVIDER_IDENTITY);
    kill_pid(layer_pid(&world, LOADER_ID));
    kill_pid(provider);
    int opened = 0;
    while (opened < MOST_STARTS + 2 && (provider = await_provider_after(&world, starts)) != 0) {
        starts = starts_of(&world, PROVIDER);
        kill_pid(provider);
        snprintf(tag, sizeof tag, "other-%d", opened);
        start_window(&world, &others[opened++], tag);
    }
    for (int index = 0; index < opened; index++) {
        CHECK(has_application(&world, &others[index], runtime_now_milliseconds()));
    }
    CHECK(is_reachable_within(REPAIR_MILLISECONDS));
    starts = starts_of(&world, PROVIDER);
    printf("a provider ending while its front door starts: %u starts, %d windows\n", (unsigned)starts, opened);
    CHECK(starts <= MOST_STARTS);
    for (int index = 0; index < opened; index++) {
        close_window(&world, &others[index]);
    }
    close_window(&world, &first);
    end_world(&world);
}

/** All windows closed on a crashing provider: the next session tries it once more, says so and opens all the same. */
static void a_new_session_tries_a_given_up_layer_once(void) {
    host_world world;
    window windows[2];
    install_session_world(&world, "reopened");
    open_window(&world, &windows[0], "one");
    tell_plugin(&world, PROVIDER, "crash", "0");
    kill_pid(layer_pid(&world, PROVIDER_IDENTITY));
    double since = runtime_now_milliseconds();
    while (starts_of(&world, PROVIDER) < MOST_STARTS && runtime_now_milliseconds() - since < CRASHING_MILLISECONDS) {
        runtime_pause_milliseconds(50);
    }
    runtime_pause_milliseconds(2 * NOTED_MILLISECONDS);
    size_t before = starts_of(&world, PROVIDER);
    CHECK(before == MOST_STARTS);
    close_window(&world, &windows[0]);
    expect_session_ended(&world, layer_pid(&world, LOADER_ID), layer_pid(&world, PROVIDER_IDENTITY));
    open_reachable(&world, &windows[0], "two");
    open_reachable(&world, &windows[1], "three");
    runtime_pause_milliseconds(4 * NOTED_MILLISECONDS);
    size_t after = starts_of(&world, PROVIDER);
    printf("a provider given up, then a new session: %u more starts\n", (unsigned)(after - before));
    CHECK(after - before == 1);
    expect_told(&windows[0], PROVIDER, 1, "the first window of the new session names it");
    expect_told(&windows[1], PROVIDER, 1, "the second too");
    CHECK(is_reachable());
    close_window(&world, &windows[1]);
    close_window(&world, &windows[0]);
    end_world(&world);
}

/** A provider that ends so early at every start: each window opens without it and says so, and it is given up once. */
static void a_window_opens_though_a_provider_ends_early(const char *kind, const char *milliseconds, const char *label) {
    host_world world;
    window only;
    install_session_world(&world, label);
    tell_plugin(&world, PROVIDER, kind, milliseconds);
    open_reachable(&world, &only, "first");
    CHECK(awaits_told(&only, GIVEN_UP, CRASHING_MILLISECONDS));
    size_t starts = starts_of(&world, PROVIDER);
    CHECK(starts <= MOST_STARTS);
    CHECK(is_reachable());
    close_window(&world, &only);
    expect_session_ended(&world, layer_pid(&world, LOADER_ID), layer_pid(&world, PROVIDER_IDENTITY));
    for (int session = 0; session < NEW_SESSIONS; session++) {
        char tag[32];
        snprintf(tag, sizeof tag, "again-%d", session);
        open_reachable(&world, &only, tag);
        CHECK(awaits_told(&only, GIVEN_UP, REPAIR_MILLISECONDS));
        expect_told(&only, PROVIDER, 1, "a new session says once what it goes on without");
        CHECK(is_reachable());
        close_window(&world, &only);
        expect_session_ended(&world, layer_pid(&world, LOADER_ID), layer_pid(&world, PROVIDER_IDENTITY));
    }
    printf("%s: %u starts, then %u in %d new sessions\n", label, (unsigned)starts,
           (unsigned)(starts_of(&world, PROVIDER) - starts), NEW_SESSIONS);
    CHECK(starts_of(&world, PROVIDER) - starts == NEW_SESSIONS);
    expect_no_socket_left(&world);
    finish_world(&world);
}

/** One provider beside the front door, in a layer of its own. */
typedef struct beside {
    const char *plugin;
    const char *language;
} beside;

static const beside providers[] = {
    {PROVIDER, SECOND_LANGUAGE}, {THIRD_PROVIDER, THIRD_LANGUAGE}, {"numbers-fourth", "fixture-four"}};

/** How a provider ends its process: as it starts, as it is ready and just after. */
static const char *const early_ends[][2] = {{"die", "0"}, {"crash", "0"}, {"crash", "300"}};

/** How many providers end early, whether one beside them works and whether the front door has one of its own. */
typedef struct session_shape {
    const char *label;
    int broken;
    int healthy;
    int optional;
} session_shape;

static int beside_count(const session_shape *shape) {
    return shape->broken + shape->healthy;
}

static long pid_beside(const host_world *world, int index) {
    char identity[128];
    snprintf(identity, sizeof identity, LOADER_ID ".%s", providers[index].language);
    return layer_pid(world, identity);
}

static void install_shape(host_world *world, const session_shape *shape, int turn) {
    char label[64];
    char plugins[256];
    snprintf(label, sizeof label, "%s-%d", shape->label, turn);
    int used = snprintf(plugins, sizeof plugins, "[\"" CONSUMER "\"%s", shape->optional ? ", \"" OWN_PROVIDER "\"" : "");
    install_session_world_requiring(world, label, ONLY_CONSUMER);
    for (int index = 0; index < beside_count(shape); index++) {
        used += snprintf(plugins + used, sizeof plugins - (size_t)used, ", \"%s\"", providers[index].plugin);
        if (index > 0) {
            list_numbers_plugin(world, providers[index].plugin, "1.0.0", providers[index].language, PROVIDES_NUMBERS);
            list_c_host_program_as(world, providers[index].language);
        }
    }
    snprintf(plugins + used, sizeof plugins - (size_t)used, "]");
    list_loader_requiring(&world->base, LOADER_ID, "1.0.1",
                          application_json(APPLICATION_ID, APPLICATION_ID, "{\"fake\": \"fixture-pkg\"}"), "[]", 0, "[]",
                          plugins);
    write_catalog(&world->base);
    CHECK(world_install(world, NULL, world->bin) == 0);
}

static void break_providers(const host_world *world, const session_shape *shape, int turn) {
    for (int index = 0; index < shape->broken; index++) {
        const char *const *end = early_ends[(turn + index) % EARLY_ENDS];
        tell_plugin(world, providers[index].plugin, end[0], end[1]);
    }
}

static void mend_providers(const host_world *world, const session_shape *shape, int turn) {
    for (int index = 0; index < shape->broken; index++) {
        stop_telling(world, providers[index].plugin, early_ends[(turn + index) % EARLY_ENDS][0]);
    }
}

/** Opens a window, within its time, that names every broken provider and reaches the one that works. */
static void open_shape(host_world *world, const session_shape *shape, window *opened, const char *tag, double most) {
    long process = 0;
    open_reachable(world, opened, tag);
    if (opened->started_after > most) {
        fprintf(stderr, "%s, %s: open only after %.0f ms\n", shape->label, tag, opened->started_after);
        check_failures++;
    }
    for (int index = 0; index < shape->broken; index++) {
        if (!awaits_told(opened, providers[index].plugin, CRASHING_MILLISECONDS)) {
            fprintf(stderr, "%s, %s: %s is not named\n", shape->label, tag, providers[index].plugin);
            check_failures++;
        }
    }
    CHECK(is_reachable());
    CHECK(!shape->optional || is_doubled("21 own\n", &process));
    if (shape->healthy) {
        CHECK(repaired_after() >= 0);
        expect_told(opened, providers[shape->broken].plugin, 0, "the provider that works is not named");
    }
}

static void end_shape(const host_world *world, const session_shape *shape) {
    long front = layer_pid(world, LOADER_ID);
    CHECK(gone_within(front, END_MILLISECONDS));
    stop_if_alive(front);
    for (int index = 0; index < beside_count(shape); index++) {
        long layer = pid_beside(world, index);
        CHECK(gone_within(layer, END_MILLISECONDS));
        stop_if_alive(layer);
    }
}

/** A first launch, one right after its window closed, one of a new session, and one while every layer is repaired. */
static void a_window_opens_whatever_ends_beside_the_front_door(const session_shape *shape, int turn) {
    host_world world;
    window windows[5];
    install_shape(&world, shape, turn);
    break_providers(&world, shape, turn);
    open_shape(&world, shape, &windows[0], "first", OPENING_MILLISECONDS);
    close_window(&world, &windows[0]);
    open_shape(&world, shape, &windows[1], "at-once", REOPENING_MILLISECONDS);
    close_window(&world, &windows[1]);
    end_shape(&world, shape);
    open_shape(&world, shape, &windows[2], "new-session", OPENING_MILLISECONDS);
    close_window(&world, &windows[2]);
    end_shape(&world, shape);
    mend_providers(&world, shape, turn);
    open_reachable(&world, &windows[3], "mended");
    break_providers(&world, shape, turn);
    for (int index = 0; index < beside_count(shape); index++) {
        kill_pid(pid_beside(&world, index));
    }
    kill_pid(layer_pid(&world, LOADER_ID));
    start_window(&world, &windows[4], "repair");
    CHECK(has_application(&world, &windows[4], runtime_now_milliseconds()));
    CHECK(windows[4].started_after < OPENING_MILLISECONDS);
    CHECK(is_reachable());
    printf("%s-%d: open after %.0f, %.0f, %.0f, %.0f and %.0f ms\n", shape->label, turn, windows[0].started_after,
           windows[1].started_after, windows[2].started_after, windows[3].started_after, windows[4].started_after);
    close_window(&world, &windows[4]);
    close_window(&world, &windows[3]);
    end_shape(&world, shape);
    expect_no_socket_left(&world);
    finish_world(&world);
}

/** Every process a hanging run of plugin noted with its start, as another may have its id by now; the count. */
static int hung_processes(const host_world *world, const char *plugin, long *pids, int most) {
    char name[256];
    snprintf(name, sizeof name, "activations.txt.%s.processes", plugin);
    char *path = runtime_joined(world->base.root, name);
    char *text = read_text_file(path);
    int count = 0;
    for (char *line = text; line != NULL && *line != 0 && count < most; line = strchr(line, '\n') + 1) {
        char *start = NULL;
        pids[count] = strtol(line, &start, 10);
        double started = strtod(start, NULL);
        CHECK(started > 0);
        meet_noted_process(pids[count++], started);
    }
    spisor_memory_release(text);
    spisor_memory_release(path);
    return count;
}

/** Lists every process that names the world, with its parent and start. */
static void list_processes_of(const host_world *world) {
    char command[2048];
#if defined(_WIN32)
    const char *slash = strrchr(world->base.root, '/');
    snprintf(command, sizeof command,
             "powershell -NoProfile -Command \"Get-CimInstance Win32_Process | Where-Object { $_.CommandLine -like '*%s*' "
             "-and $_.Name -ne 'powershell.exe' -and $_.Name -ne 'cmd.exe' } | ForEach-Object { '{0} of {1} since {2:o}: "
             "{3}' -f $_.ProcessId, $_.ParentProcessId, $_.CreationDate, $_.CommandLine }\" 1>&2",
             slash == NULL ? world->base.root : slash + 1);
#else
    snprintf(command, sizeof command, "ps -Ao pid,ppid,lstart,args | grep '%s' | grep -v grep 1>&2", world->base.root);
#endif
    fflush(stderr);
    (void)!system(command);
}

static void show_state_file(const host_world *world, const char *name) {
    char *path = runtime_joined(world->base.state, name);
    char *text = read_text_file(path);
    fprintf(stderr, "%s: %s\n", name, text);
    spisor_memory_release(text);
    spisor_memory_release(path);
}

/** Shows what every layer noted of itself and who holds it. */
static void show_process_files(const host_world *world) {
    spisor_directory_listing listing = {NULL, 0};
    char *folder = runtime_joined(world->base.state, "processes");
    CHECK(spisor_list_directory(folder, &listing) == SPISOR_OK);
    for (size_t index = 0; index < listing.count; index++) {
        char name[512];
        snprintf(name, sizeof name, "processes/%s", listing.entries[index].name);
        if (strstr(name, ".json") != NULL) {
            show_state_file(world, name);
        }
    }
    spisor_free_directory_listing(&listing);
    spisor_memory_release(folder);
}

/**
 * Tells what is known of the process of the run at index of count that outlived its end, and keeps the world's folder,
 * its logs included, in the place of one kept before.
 */
static void tell_of_left_behind(const host_world *world, long pid, int index, int count) {
    static const char kept[] = TEST_BUILD_FOLDER "/left-behind";
    fprintf(stderr, "process %ld runs since %.17g and is run %d of %d: %s should have ended it\n", pid,
            runtime_process_start((double)pid), index + 1, count,
            index + 1 < count ? "the window's watch before it started the next run, or that run, which waits for its end,"
                              : "the window's watch as it gave the provider up, or the launcher as the window closed,");
    show_process_files(world);
    show_state_file(world, "wire/" LOADER_ID ".json");
    list_processes_of(world);
    runtime_remove_tree(kept);
    copy_tree(world->base.root, kept);
    fprintf(stderr, "its folder is kept at %s\n", kept);
}

/** Expects plugin to have hung and no process of those runs to be left, most of them running to begin with. */
static void expect_no_hung_process(const host_world *world, const char *plugin, const char *label) {
    long pids[MOST_HUNG];
    int count = hung_processes(world, plugin, pids, MOST_HUNG);
    if (count == 0) {
        fprintf(stderr, "%s: %s never hung\n", label, plugin);
        check_failures++;
    }
    for (int index = 0; index < count; index++) {
        if (!gone_within(pids[index], HUNG_ALLOWANCE)) {
            fprintf(stderr, "%s: process %ld of %s was left behind\n", label, pids[index], plugin);
            check_failures++;
            tell_of_left_behind(world, pids[index], index, count);
            stop_if_alive(pids[index]);
        }
    }
}

/** Waits until plugin hung for that many times. */
static void await_hung_processes(const host_world *world, const char *plugin, int times) {
    long pids[MOST_HUNG];
    double since = runtime_now_milliseconds();
    while (hung_processes(world, plugin, pids, MOST_HUNG) < times) {
        if (runtime_now_milliseconds() - since > START_TIMEOUT) {
            fprintf(stderr, "%s did not hang %d times\n", plugin, times);
            check_failures++;
            return;
        }
        runtime_pause_milliseconds(20);
    }
}

/** Has the broken providers of shape hang, each other one in its load, the rest as they start. */
static void hang_providers(const host_world *world, const session_shape *shape, int turn) {
    for (int index = 0; index < shape->broken; index++) {
        tell_plugin(world, providers[index].plugin, (turn + index) % 2 == 0 ? "load" : "slow", HANGING_FOR);
    }
}

/** Opens a window beside hanging providers: all of them are waited for at once, named, and none is left at the close. */
static void open_beside_hanging(host_world *world, const session_shape *shape, window *opened, const char *tag) {
    open_reachable(world, opened, tag);
    if (opened->started_after > HANGING_OPEN_MILLISECONDS) {
        fprintf(stderr, "%s, %s: open only after %.0f ms\n", shape->label, tag, opened->started_after);
        check_failures++;
    }
    for (int index = 0; index < shape->broken; index++) {
        CHECK(awaits_told(opened, providers[index].plugin, REPAIR_MILLISECONDS));
        expect_told(opened, "was not ready within 4 seconds", (size_t)shape->broken, "each line says why");
    }
    if (shape->healthy) {
        expect_told(opened, providers[shape->broken].plugin, 0, "the provider that works is not named");
        CHECK(repaired_after() >= 0);
    }
    close_window(world, opened);
    for (int index = 0; index < shape->broken; index++) {
        expect_no_hung_process(world, providers[index].plugin, tag);
    }
}

static void a_window_opens_beside_providers_that_hang(const session_shape *shape, int turn) {
    host_world world;
    window only;
    install_shape(&world, shape, turn);
    world.ready_timeout = "4000";
    hang_providers(&world, shape, turn);
    open_beside_hanging(&world, shape, &only, "first");
    printf("%s-%d hanging: open after %.0f ms", shape->label, turn, only.started_after);
    end_shape(&world, shape);
    expect_no_socket_left(&world);
    open_beside_hanging(&world, shape, &only, "new-session");
    printf(" and %.0f ms\n", only.started_after);
    end_shape(&world, shape);
    expect_no_socket_left(&world);
    finish_world(&world);
}

/** The front door ends as well, so the launch is refused, naming where to look. */
static void a_refused_launch_leaves_no_hanging_layer(const char *kind, const char *label) {
    host_world world;
    window only;
    install_session_world(&world, label);
    tell_plugin(&world, PROVIDER, kind, HANGING_FOR);
    tell_plugin(&world, CONSUMER, "die", "0");
    start_window(&world, &only, "refused");
    CHECK(program_finish(&only.launcher, START_TIMEOUT) == 1);
    expect_contains(only.launcher.err, "/logs", "where the plugins write what went wrong");
    program_free(&only.launcher);
    expect_no_hung_process(&world, PROVIDER, label);
    end_world(&world);
}

/** Has the programs this one starts hear Ctrl+C, which one started in the background passes on being deaf to. */
static void let_programs_be_interrupted(void) {
#if defined(_WIN32)
    SetConsoleCtrlHandler(NULL, FALSE);
#else
    signal(SIGINT, SIG_DFL);
#endif
}

/** Ctrl+C as a terminal sends it. */
static void interrupt_launcher(const window *opened) {
#if defined(_WIN32)
    FreeConsole();
    CHECK(AttachConsole((DWORD)opened->launcher.child.pid));
    SetConsoleCtrlHandler(NULL, TRUE);
    CHECK(GenerateConsoleCtrlEvent(CTRL_C_EVENT, 0));
    runtime_pause_milliseconds(200);
    FreeConsole();
    SetConsoleCtrlHandler(NULL, FALSE);
#else
    CHECK(kill((pid_t)opened->launcher.child.pid, SIGINT) == 0);
#endif
}

static void an_interrupted_launch_leaves_no_hanging_layer(const char *kind, const char *label) {
    host_world world;
    window only;
    install_session_world(&world, label);
    tell_plugin(&world, PROVIDER, kind, HANGING_FOR);
    let_programs_be_interrupted();
    start_window(&world, &only, "interrupted");
    await_hung_processes(&world, PROVIDER, 1);
    double since = runtime_now_milliseconds();
    interrupt_launcher(&only);
    CHECK(program_finish(&only.launcher, START_TIMEOUT) == INTERRUPTED_CODE);
    CHECK(runtime_now_milliseconds() - since < CLOSE_MILLISECONDS);
    program_free(&only.launcher);
    expect_no_hung_process(&world, PROVIDER, label);
    end_world(&world);
}

/** The launcher is ended hard, so only the next launch can end what it left; the provider, mended since, comes in then. */
static void the_next_launch_ends_a_hanging_layer_left_behind(const char *kind, const char *label) {
    host_world world;
    window windows[2];
    install_session_world(&world, label);
    tell_plugin(&world, PROVIDER, kind, HANGING_FOR);
    start_window(&world, &windows[0], "killed");
    await_hung_processes(&world, PROVIDER, 1);
    kill_child(&windows[0].launcher.child);
    release_child(&windows[0].launcher.child);
    stop_telling(&world, PROVIDER, kind);
    open_reachable(&world, &windows[1], "next");
    CHECK(windows[1].started_after < HANGING_OPEN_MILLISECONDS);
    expect_no_hung_process(&world, PROVIDER, label);
    CHECK(repaired_after() >= 0);
    close_window(&world, &windows[1]);
    end_world(&world);
}

/** No layer beside it: the next launch would join the one left behind, or lose sight of it once it is long unheard. */
static void a_later_launch_ends_a_front_door_that_hung_alone(const char *label, unsigned after) {
    host_world world;
    window windows[2];
    install_session_world_requiring(&world, label, ONLY_CONSUMER);
    tell_plugin(&world, CONSUMER, "load", HANGING_FOR);
    start_window(&world, &windows[0], "killed");
    await_hung_processes(&world, CONSUMER, 1);
    kill_child(&windows[0].launcher.child);
    release_child(&windows[0].launcher.child);
    stop_telling(&world, CONSUMER, "load");
    runtime_pause_milliseconds(after);
    double since = runtime_now_milliseconds();
    start_window(&world, &windows[1], "next");
    CHECK(has_application(&world, &windows[1], since));
    printf("%s: the next window opened after %.0f ms\n", label, windows[1].started_after);
    expect_no_hung_process(&world, CONSUMER, label);
    close_window(&world, &windows[1]);
    end_world(&world);
}

/** Has the front door that is still starting seem to have started longer ago than a stamp counts. */
static void have_started_long_ago(const host_world *world) {
    static const char file[] = "processes/" LOADER_ID ".json";
    cJSON *record = json_in(world->base.state, file);
    cJSON *time = cJSON_GetObjectItemCaseSensitive(record, "aliveAwake");
    CHECK(time != NULL && cJSON_IsNull(cJSON_GetObjectItemCaseSensitive(record, "checkMilliseconds")));
    (void)cJSON_SetNumberValue(time, runtime_clock_milliseconds() - UNHEARD_START_MILLISECONDS);
    char *text = cJSON_PrintUnformatted(record);
    write_in(world->base.state, file, text);
    cJSON_free(text);
    cJSON_Delete(record);
}

/** Its stamp is as old as its start until it is ready, so it is no sign that a front door still starting is gone. */
static void a_window_opened_while_the_front_door_starts_for_long_shares_it(void) {
    host_world world;
    window windows[2];
    install_session_world_requiring(&world, "long-start", ONLY_CONSUMER);
    tell_plugin(&world, CONSUMER, "slow", LONG_START);
    double since = runtime_now_milliseconds();
    start_window(&world, &windows[0], "one");
    long front = await_holders(&world, LOADER_ID, 1);
    have_started_long_ago(&world);
    start_window(&world, &windows[1], "two");
    CHECK(has_application(&world, &windows[0], since) && has_application(&world, &windows[1], since));
    CHECK(layer_pid(&world, LOADER_ID) == front);
    CHECK(starts_of(&world, CONSUMER) == 1);
    CHECK(is_reachable());
    close_window(&world, &windows[1]);
    close_window(&world, &windows[0]);
    end_world(&world);
}

/** Has the provider that hangs seem to have started an hour from now, as where the clock was set back since. */
static void have_started_in_an_hour(const host_world *world) {
    static const char *const files[] = {"processes/" PROVIDER_IDENTITY ".json", "processes/" PROVIDER_IDENTITY ".ready.json"};
    static const char *const times[] = {"aliveAt", "publishedAt"};
    for (int index = 0; index < 2; index++) {
        cJSON *record = json_in(world->base.state, files[index]);
        cJSON *time = cJSON_GetObjectItemCaseSensitive(record, times[index]);
        CHECK(time != NULL);
        (void)cJSON_SetNumberValue(time, runtime_now_milliseconds() + HOUR_MILLISECONDS);
        char *text = cJSON_PrintUnformatted(record);
        write_in(world->base.state, files[index], text);
        cJSON_free(text);
        cJSON_Delete(record);
    }
}

static void a_hanging_provider_is_ended_though_the_clock_was_set_back(void) {
    host_world world;
    window only;
    long hung = 0;
    install_session_world(&world, "clock-set-back");
    world.ready_timeout = "2500";
    tell_plugin(&world, PROVIDER, "slow", HANGING_FOR);
    open_reachable(&world, &only, "one");
    CHECK(hung_processes(&world, PROVIDER, &hung, 1) == 1);
    have_started_in_an_hour(&world);
    CHECK(gone_within(hung, 2 * REPAIR_MILLISECONDS));
    close_window(&world, &only);
    end_world(&world);
}

/** How far a provider nobody holds any more had come with leaving when it hung. */
typedef enum leaving { STILL_NAMED, NAMED_BY_NOBODY } leaving;

/** Has the provider's last record name other in its place, but with the start the provider had. */
static void give_ready_id_on(const host_world *world, long other) {
    cJSON *record = json_in(world->base.state, "processes/" PROVIDER_IDENTITY ".ready.json");
    cJSON *pid = cJSON_GetObjectItemCaseSensitive(record, "pid");
    CHECK(pid != NULL);
    (void)cJSON_SetNumberValue(pid, (double)other);
    char *text = cJSON_PrintUnformatted(record);
    write_in(world->base.state, "processes/" PROVIDER_IDENTITY ".ready.json", text);
    cJSON_free(text);
    cJSON_Delete(record);
}

/** The session gave up, so its provider is held by nobody and leaves by itself, unless it is stopped before: 0 for gone. */
static int hang_unheld_provider(const host_world *world, window *only, long *provider, leaving how) {
    *provider = layer_pid(world, PROVIDER_IDENTITY);
    tell_plugin(world, CONSUMER, "crash", "0");
    kill_pid(layer_pid(world, LOADER_ID));
    CHECK(awaits_told(only, "lost its plugins", CRASHING_MILLISECONDS));
    char *record = runtime_joined(world->base.state, "processes/" PROVIDER_IDENTITY ".ready.json");
    int hangs = hold_met_process(*provider, 1) == KNOWN_TOLD && spisor_probe_file(record) == SPISOR_FILE_PRESENT;
    spisor_memory_release(record);
    if (!hangs) {
        stop_if_alive(*provider);
        return 0;
    }
    if (how == NAMED_BY_NOBODY) {
        char *holders = runtime_joined(world->base.state, "processes/" PROVIDER_IDENTITY ".json");
        CHECK(runtime_remove_file_entry(holders) == RUNTIME_ENTRY_DONE);
        spisor_memory_release(holders);
    }
    runtime_pause_milliseconds(UNHEARD_MILLISECONDS);
    stop_telling(world, CONSUMER, "crash");
    return 1;
}

/** Nobody repairs the session any more when its provider hangs, and it would not notice that the window closes. */
static int a_hanging_provider_goes_with_the_last_window(const char *label, leaving how) {
    host_world world;
    window only;
    long provider = 0;
    install_session_world(&world, label);
    open_window(&world, &only, "one");
    int hangs = hang_unheld_provider(&world, &only, &provider, how);
    close_window(&world, &only);
    if (hangs) {
        char *record = runtime_joined(world.base.state, "processes/" PROVIDER_IDENTITY ".ready.json");
        CHECK(gone_within(provider, STOP_ALLOWANCE));
        CHECK(spisor_probe_file(record) == SPISOR_FILE_MISSING);
        spisor_memory_release(record);
        stop_if_alive(provider);
    }
    end_world(&world);
    return hangs;
}

static int is_met_leaving(const host_world *world, long provider) {
    return is_leaving_as(world, PROVIDER_IDENTITY, provider);
}

static int has_saved(const host_world *world, const char *plugin) {
    return has_saved_beside(world, "activations.txt", plugin);
}

/** It ends its plugins in order, one of which saves what it holds last, and the window waits for that. */
static void a_provider_that_takes_long_to_leave_saves_its_state(void) {
    host_world world;
    window only;
    install_session_world(&world, "slow-to-leave");
    open_window(&world, &only, "one");
    long provider = layer_pid(&world, PROVIDER_IDENTITY);
    tell_plugin(&world, PROVIDER, "leave", LEAVES_WITHIN);
    tell_plugin(&world, CONSUMER, "crash", "0");
    kill_pid(layer_pid(&world, LOADER_ID));
    CHECK(awaits_told(&only, "lost its plugins", CRASHING_MILLISECONDS));
    CHECK(is_met_leaving(&world, provider));
    close_window(&world, &only);
    CHECK(gone_within(provider, STOP_ALLOWANCE));
    char *left = runtime_joined(world.base.root, "activations.txt." PROVIDER ".left");
    CHECK(spisor_probe_file(left) == SPISOR_FILE_PRESENT);
    spisor_memory_release(left);
    end_world(&world);
}

/** The next window comes while the provider of the last one is still ending its plugins, and lets it finish. */
static void a_window_opened_while_a_provider_leaves_lets_it_save_its_state(void) {
    host_world world;
    window windows[2];
    install_session_world(&world, "opened-while-leaving");
    open_window(&world, &windows[0], "one");
    long provider = layer_pid(&world, PROVIDER_IDENTITY);
    tell_plugin(&world, PROVIDER, "leave", LEAVES_LATE);
    close_window(&world, &windows[0]);
    CHECK(is_met_leaving(&world, provider));
    double since = runtime_now_milliseconds();
    start_window(&world, &windows[1], "two");
    CHECK(has_application(&world, &windows[1], since));
    printf("opened-while-leaving: the window opened after %.0f ms\n", windows[1].started_after);
    char *left = runtime_joined(world.base.root, "activations.txt." PROVIDER ".left");
    CHECK(spisor_probe_file(left) == SPISOR_FILE_PRESENT);
    CHECK(is_reachable());
    CHECK(layer_pid(&world, PROVIDER_IDENTITY) != provider);
    stop_telling(&world, PROVIDER, "leave");
    close_window(&world, &windows[1]);
    spisor_memory_release(left);
    end_world(&world);
}

/** The user loses patience while the launch waits, and tries again: neither launch cuts off the layer that leaves. */
static void a_launch_interrupted_while_a_layer_leaves_lets_it_save_its_state(const char *label, const char *plugin,
                                                                            const char *identity) {
    host_world world;
    window windows[3];
    char still_ending[128];
    snprintf(still_ending, sizeof still_ending, "waiting for %s of " LOADER_ID " to end", plugin);
    install_session_world(&world, label);
    let_programs_be_interrupted();
    open_window(&world, &windows[0], "one");
    long leaving_layer = layer_pid(&world, identity);
    tell_plugin(&world, plugin, "leave", LEAVES_LAST);
    close_window(&world, &windows[0]);
    CHECK(is_leaving_as(&world, identity, leaving_layer));
    start_window(&world, &windows[1], "interrupted");
    CHECK(awaits_told(&windows[1], still_ending, SAID_WITHIN));
    interrupt_launcher(&windows[1]);
    double since = runtime_now_milliseconds();
    CHECK(program_finish(&windows[1].launcher, START_TIMEOUT) == INTERRUPTED_CODE);
    CHECK(runtime_now_milliseconds() - since < CLOSE_MILLISECONDS);
    program_free(&windows[1].launcher);
    CHECK(is_met_running(leaving_layer));
    since = runtime_now_milliseconds();
    start_window(&world, &windows[2], "again");
    CHECK(has_application(&world, &windows[2], since));
    CHECK(has_saved(&world, plugin));
    CHECK(is_reachable());
    stop_telling(&world, plugin, "leave");
    close_window(&world, &windows[2]);
    end_world(&world);
}

/** One launch gives a provider its time, so the next waits for that launch: it says so, and is let go of by itself. */
static void a_launch_that_waits_for_another_says_so_and_is_let_go(void) {
    host_world world;
    window windows[3];
    install_session_world(&world, "waits-for-launch");
    let_programs_be_interrupted();
    open_window(&world, &windows[0], "one");
    long provider = layer_pid(&world, PROVIDER_IDENTITY);
    tell_plugin(&world, PROVIDER, "leave", LEAVES_LAST);
    close_window(&world, &windows[0]);
    CHECK(is_met_leaving(&world, provider));
    double since = runtime_now_milliseconds();
    start_window(&world, &windows[1], "first");
    CHECK(awaits_told(&windows[1], STILL_ENDING, SAID_WITHIN));
    start_window(&world, &windows[2], "second");
    CHECK(awaits_told(&windows[2], "spisor: waiting for another launch of " LOADER_ID " to start its plugins, up to ",
                      SAID_WITHIN));
    double interrupted = runtime_now_milliseconds();
    interrupt_launcher(&windows[2]);
    CHECK(program_finish(&windows[2].launcher, START_TIMEOUT) == INTERRUPTED_CODE);
    CHECK(runtime_now_milliseconds() - interrupted < CLOSE_MILLISECONDS);
    program_free(&windows[2].launcher);
    CHECK(has_application(&world, &windows[1], since));
    CHECK(is_reachable());
    stop_telling(&world, PROVIDER, "leave");
    close_window(&world, &windows[1]);
    end_world(&world);
}

/**
 * Has nobody hold identity's layer while its window is open, as when it lost another it cannot do without. Under the
 * lock, as a beat of the layer that has just read its holders would otherwise write them back.
 */
static void let_go_of(const host_world *world, const char *identity) {
    char name[256];
    snprintf(name, sizeof name, "processes/%s.json", identity);
    char *holders = runtime_joined(world->base.state, name);
    runtime_holders_guard *guard = lock_holders_of(world, identity);
    CHECK(runtime_remove_file_entry(holders) == RUNTIME_ENTRY_DONE);
    runtime_unlock_holders(guard);
    spisor_memory_release(holders);
}

/** The front door that leaves an open window ends its plugins, and another takes its place. */
static void a_front_door_that_leaves_an_open_window_saves_its_state(void) {
    host_world world;
    window only;
    long process = 0;
    install_session_world(&world, "front-leaves");
    open_window(&world, &only, "one");
    long leaving = layer_pid(&world, LOADER_ID);
    tell_plugin(&world, CONSUMER, "leave", LEAVES_LATE);
    let_go_of(&world, LOADER_ID);
    CHECK(gone_within(leaving, 2 * REPAIR_MILLISECONDS));
    CHECK(has_saved(&world, CONSUMER));
    stop_telling(&world, CONSUMER, "leave");
    double since = runtime_now_milliseconds();
    while (!reaches_the_provider(&process) && runtime_now_milliseconds() - since < CRASHING_MILLISECONDS) {
        runtime_pause_milliseconds(50);
    }
    CHECK(reaches_the_provider(&process) && layer_pid(&world, LOADER_ID) != leaving);
    close_window(&world, &only);
    end_world(&world);
}

/** A front door that can do without its provider, which cannot do without one in a third layer. */
static void install_needy_provider(host_world *world, const char *label) {
    install_session_world_requiring(world, label, ONLY_CONSUMER);
    list_numbers_plugin(world, PROVIDER, "1.1.0", SECOND_LANGUAGE,
                        "{\"provides\": [\"session.numbers\"], \"consumes\": [\"session.deep\"]}");
    list_numbers_plugin(world, THIRD_PROVIDER, "1.0.0", THIRD_LANGUAGE, "{\"provides\": [\"session.deep\"]}");
    list_c_host_program_as(world, THIRD_LANGUAGE);
    list_loader_requiring(&world->base, LOADER_ID, "1.0.1",
                          application_json(APPLICATION_ID, APPLICATION_ID, "{\"fake\": \"fixture-pkg\"}"), "[]", 0, "[]",
                          "[\"" CONSUMER "\", \"" OWN_PROVIDER "\", \"" PROVIDER "\", \"" THIRD_PROVIDER "\"]");
    write_catalog(&world->base);
    CHECK(world_install(world, NULL, world->bin) == 0);
}

/** Waits until the holders of the provider name it no more though a window still holds it; 0 when it left at once. */
static int is_met_stepping_down(const host_world *world, long provider) {
    double since = runtime_now_milliseconds();
    while (layer_pid(world, PROVIDER_IDENTITY) == provider && runtime_now_milliseconds() - since < REPAIR_MILLISECONDS) {
        runtime_pause_milliseconds(5);
    }
    return layer_pid(world, PROVIDER_IDENTITY) == 0 && is_met_running(provider);
}

/**
 * A provider that lost the one it needs leaves its open window, as nobody repaired that in time: the launcher stood
 * still. Once that goes on, it lets the provider end its plugins. The one lost takes longer to come back, as with that the
 * whole session would be formed again.
 */
static void a_provider_that_leaves_an_open_window_saves_its_state(void) {
    host_world world;
    window only;
    install_needy_provider(&world, "provider-leaves");
    open_window(&world, &only, "one");
    long launcher = (long)only.launcher.child.pid;
    long provider = layer_pid(&world, PROVIDER_IDENTITY);
    tell_plugin(&world, PROVIDER, "leave", LEAVES_LAST);
    tell_plugin(&world, THIRD_PROVIDER, "slow", LONG_AWAY);
    meet_process(launcher);
    hold_still(launcher, 1);
    kill_pid(layer_pid(&world, LOADER_ID "." THIRD_LANGUAGE));
    CHECK(is_met_stepping_down(&world, provider));
    hold_still(launcher, 0);
    CHECK(gone_within(provider, 2 * REPAIR_MILLISECONDS));
    CHECK(has_saved(&world, PROVIDER));
    CHECK(is_reachable());
    stop_telling(&world, PROVIDER, "leave");
    stop_telling(&world, THIRD_PROVIDER, "slow");
    close_window(&world, &only);
    end_world(&world);
}

/** The session gave up, so its provider leaves by itself, which takes it longer than its user waits. */
static void a_closing_window_says_what_it_waits_for_and_is_let_go(void) {
    host_world world;
    window only;
    install_session_world(&world, "impatient-close");
    let_programs_be_interrupted();
    open_window(&world, &only, "one");
    long provider = layer_pid(&world, PROVIDER_IDENTITY);
    tell_plugin(&world, PROVIDER, "leave", LEAVES_LAST);
    tell_plugin(&world, CONSUMER, "crash", "0");
    kill_pid(layer_pid(&world, LOADER_ID));
    CHECK(awaits_told(&only, "lost its plugins", CRASHING_MILLISECONDS));
    CHECK(is_met_leaving(&world, provider));
    release_application(&world, only.tag);
    CHECK(awaits_told(&only, STILL_ENDING, SAID_WITHIN));
    interrupt_launcher(&only);
    double since = runtime_now_milliseconds();
    CHECK(program_finish(&only.launcher, START_TIMEOUT) == 0);
    CHECK(runtime_now_milliseconds() - since < CLOSE_MILLISECONDS);
    expect_told(&only, STILL_ENDING, 1, "said once");
    program_free(&only.launcher);
    CHECK(is_met_running(provider) && !has_saved(&world, PROVIDER));
    CHECK(gone_within(provider, REPAIR_MILLISECONDS));
    CHECK(has_saved(&world, PROVIDER));
    end_world(&world);
}

/** Installs a third provider in a layer of its own beside the two of the session. */
static void install_two_providers(host_world *world, const char *label) {
    const char *extra[] = {"--plugin", THIRD_PROVIDER, NULL};
    install_session_world(world, label);
    list_numbers_plugin(world, THIRD_PROVIDER, "1.0.0", THIRD_LANGUAGE, PROVIDES_NUMBERS);
    list_c_host_program_as(world, THIRD_LANGUAGE);
    write_catalog(&world->base);
    CHECK(world_install(world, extra, world->bin) == 0);
    world->ready_timeout = SHORT_WAIT;
}

/** Both have the same 10 seconds, not one after the other. */
static void two_layers_that_hang_while_they_leave_go_together(void) {
    static const char *const IDENTITIES[] = {PROVIDER_IDENTITY, LOADER_ID "." THIRD_LANGUAGE};
    host_world world;
    window only;
    long hanging[2];
    install_two_providers(&world, "two-hung-while-leaving");
    open_window(&world, &only, "one");
    for (int index = 0; index < 2; index++) {
        hanging[index] = layer_pid(&world, IDENTITIES[index]);
    }
    tell_plugin(&world, PROVIDER, "leave", LEAVES_LAST);
    tell_plugin(&world, THIRD_PROVIDER, "leave", LEAVES_LAST);
    tell_plugin(&world, CONSUMER, "crash", "0");
    kill_pid(layer_pid(&world, LOADER_ID));
    CHECK(awaits_told(&only, "lost its plugins", CRASHING_MILLISECONDS));
    for (int index = 0; index < 2; index++) {
        CHECK(is_leaving_as(&world, IDENTITIES[index], hanging[index]));
        hold_still(hanging[index], 1);
    }
    double since = runtime_now_milliseconds();
    close_window(&world, &only);
    double took = runtime_now_milliseconds() - since;
    printf("two-hung-while-leaving: the window closed after %.0f ms\n", took);
    CHECK(took < BOTH_HUNG_MILLISECONDS);
    for (int index = 0; index < 2; index++) {
        CHECK(gone_within(hanging[index], STOP_ALLOWANCE));
        stop_if_alive(hanging[index]);
    }
    stop_telling(&world, CONSUMER, "crash");
    stop_telling(&world, PROVIDER, "leave");
    stop_telling(&world, THIRD_PROVIDER, "leave");
    end_world(&world);
}

/** Writes a file at path, its hash into hash, and answers in how many milliseconds this machine reads it at best. */
static double write_read_file(const char *path, char hash[DOWNLOAD_SHA256_HEX_SIZE]) {
    double best = INFINITY;
    FILE *file = fopen(path, "wb");
    CHECK(file != NULL && fseek(file, READ_FILE_SIZE - 1, SEEK_SET) == 0 && fputc(0, file) == 0);
    CHECK(file != NULL && fclose(file) == 0);
    for (int time = 0; time < 3; time++) {
        double since = runtime_now_milliseconds();
        CHECK(spisor_sha256_file(path, hash) == SPISOR_OK);
        best = fmin(best, fmax(runtime_now_milliseconds() - since, 1));
    }
    return best;
}

/** Lists in recorded, a marker, the file of hash under as many names as it takes to read for milliseconds. */
static void list_for(cJSON *recorded, const char *hash, double each, double milliseconds) {
    cJSON *files = cJSON_GetObjectItemCaseSensitive(recorded, "files");
    cJSON *sizes = cJSON_GetObjectItemCaseSensitive(recorded, "sizes");
    char name[4096] = READ_FILE;
    double listed = 0;
    for (; listed < milliseconds && strlen(name) + 3 < sizeof name; listed += each) {
        cJSON_AddStringToObject(files, name, hash);
        cJSON_AddNumberToObject(sizes, name, READ_FILE_SIZE);
        memmove(name + 2, name, strlen(name) + 1);
        memcpy(name, "./", 2);
    }
    CHECK(listed >= milliseconds);
}

/** Has the installed version of id take milliseconds to read through, whatever the machine. */
static void install_slow_to_read(const host_world *world, const char *id, const char *version, double milliseconds) {
    char name[256];
    snprintf(name, sizeof name, "bundles/%s/%s", id, version);
    char *directory = runtime_joined(world->base.cache, name);
    char *path = runtime_joined(directory, READ_FILE);
    char *marker = runtime_joined(directory, RUNTIME_INSTALL_MARKER);
    cJSON *recorded = json_in(directory, RUNTIME_INSTALL_MARKER);
    char hash[DOWNLOAD_SHA256_HEX_SIZE];
    double each = write_read_file(path, hash);
    list_for(recorded, hash, each, milliseconds);
    char *text = cJSON_Print(recorded);
    write_file(marker, text);
    cJSON_free(text);
    cJSON_Delete(recorded);
    spisor_memory_release(marker);
    spisor_memory_release(path);
    spisor_memory_release(directory);
}

/** Its check for updates reads every installed file, which nobody waits for then: it slowed the windows after it. */
static void a_front_door_that_checks_for_updates_ends_at_once(void) {
    host_world world;
    window only;
    install_session_world(&world, "ends-checking");
    install_slow_to_read(&world, LOADER_ID, "1.0.0", 3 * (CHECKING_MILLISECONDS + ENDS_CHECKING_MILLISECONDS));
    open_window(&world, &only, "one");
    long front = layer_pid(&world, LOADER_ID);
    runtime_pause_milliseconds(CHECKING_MILLISECONDS);
    CHECK(is_met_running(front));
    double since = runtime_now_milliseconds();
    close_window(&world, &only);
    CHECK(gone_within(front, START_TIMEOUT));
    double took = runtime_now_milliseconds() - since;
    printf("ends-checking: the front door was gone after %.0f ms\n", took);
    CHECK(took < ENDS_CHECKING_MILLISECONDS);
    end_world(&world);
}

/** Nor is one taken for hung while it checks, that has no other layer: its windows ended it for that, again and again. */
static void a_front_door_that_checks_for_updates_goes_on_serving(void) {
    host_world world;
    window only;
    install_session_world_requiring(&world, "serves-checking", WITH_OWN);
    install_slow_to_read(&world, LOADER_ID, "1.0.0", 3 * UNHEARD_MILLISECONDS);
    open_reachable(&world, &only, "one");
    long front = layer_pid(&world, LOADER_ID);
    double since = runtime_now_milliseconds();
    while (runtime_now_milliseconds() - since < SERVES_CHECKING_MILLISECONDS && is_reachable()) {
        runtime_pause_milliseconds(50);
    }
    printf("serves-checking: answered for %.0f ms\n", runtime_now_milliseconds() - since);
    CHECK(is_reachable());
    CHECK(layer_pid(&world, LOADER_ID) == front);
    since = runtime_now_milliseconds();
    close_window(&world, &only);
    CHECK(gone_within(front, START_TIMEOUT));
    CHECK(runtime_now_milliseconds() - since < ENDS_CHECKING_MILLISECONDS);
    end_world(&world);
}

/** A server that never says a word to whoever connects; its address into url, for a source of a catalog. */
static socket_handle start_silent_server(char *url, size_t capacity) {
    struct sockaddr_in address = loopback(free_port());
    socket_handle server = socket(AF_INET, SOCK_STREAM, 0);
    CHECK(bind(server, (struct sockaddr *)&address, sizeof address) == 0 && listen(server, 16) == 0);
    snprintf(url, capacity, "https://127.0.0.1:%u/index.json", (unsigned)ntohs(address.sin_port));
    return server;
}

/** The settings of spisor-host, which name the catalog sources of every loader. */
static char *ecosystem_settings_path(const host_world *world) {
    cJSON *registration = json_in(world->base.state, "hosts/spisor-host.json");
    const char *home = cJSON_GetStringValue(cJSON_GetObjectItemCaseSensitive(registration, "home"));
    CHECK(home != NULL);
    char *path = runtime_joined(home == NULL ? "" : home, "config/settings.json");
    cJSON_Delete(registration);
    return path;
}

/** Has the loader's own settings name the server at url beside the source every loader has, for its check to ask. */
static void add_source(const host_world *world, const char *url) {
    char *path = ecosystem_settings_path(world);
    char *shared = read_text_file(path);
    cJSON *ecosystem = cJSON_Parse(shared);
    cJSON *catalog = cJSON_DetachItemFromObjectCaseSensitive(ecosystem, "catalog");
    cJSON *source = cJSON_CreateObject();
    cJSON_AddStringToObject(source, "kind", "https");
    cJSON_AddStringToObject(source, "url", url);
    CHECK(cJSON_AddItemToArray(cJSON_GetObjectItemCaseSensitive(catalog, "sources"), source));
    cJSON *settings = json_in(world->base.user, LOADER_SETTINGS);
    CHECK(cJSON_AddItemToObject(settings, "catalog", catalog));
    char *text = cJSON_Print(settings);
    write_in(world->base.user, LOADER_SETTINGS, text);
    cJSON_free(text);
    cJSON_Delete(settings);
    cJSON_Delete(ecosystem);
    spisor_memory_release(shared);
    spisor_memory_release(path);
}

/** Whoever connects to server first, NO_SOCKET when nobody does within milliseconds. */
static socket_handle connected_within(socket_handle server, long milliseconds) {
    fd_set reading;
    struct timeval wait = {milliseconds / 1000, 0};
    FD_ZERO(&reading);
    FD_SET(server, &reading);
    return select((int)server + 1, &reading, NULL, NULL, &wait) > 0 ? accept(server, NULL, NULL) : NO_SOCKET;
}

static int is_front_door_unheld(const host_world *world) {
    return layer_pid(world, LOADER_ID) == 0;
}

/** The last window closed while the check waits for a server, which says nothing until the front door is gone. */
static void a_front_door_that_waits_for_a_server_ends_without_it(void) {
    host_world world;
    window windows[2];
    char url[64];
    install_session_world_requiring(&world, "hangs-checking", WITH_OWN);
    socket_handle server = start_silent_server(url, sizeof url);
    add_source(&world, url);
    open_reachable(&world, &windows[0], "one");
    long front = layer_pid(&world, LOADER_ID);
    socket_handle asked = connected_within(server, START_TIMEOUT);
    CHECK(asked != NO_SOCKET);
    close_window(&world, &windows[0]);
    CHECK(awaits(is_front_door_unheld, &world, REPAIR_MILLISECONDS));
    double since = runtime_now_milliseconds();
    open_reachable(&world, &windows[1], "two");
    double took = runtime_now_milliseconds() - since;
    printf("hangs-checking: the next window opened after %.0f ms\n", took);
    CHECK(took < ORDINARY_CLOSE_MILLISECONDS);
    CHECK(gone_within(front, ENDS_CHECKING_MILLISECONDS));
    if (asked != NO_SOCKET) {
        close_socket(asked);
    }
    close_socket(server);
    CHECK(is_reachable());
    close_window(&world, &windows[1]);
    end_world(&world);
}

/** Only a layer that is leaving is waited for: one that serves is left to notice that nobody holds it. */
static void an_ordinary_close_waits_for_nobody(void) {
    host_world world;
    window only;
    install_session_world(&world, "ordinary-close");
    open_window(&world, &only, "one");
    double since = runtime_now_milliseconds();
    release_application(&world, only.tag);
    CHECK(launcher_answer(&only) == 0);
    int is_told_waiting = times_in(only.launcher.err, "waiting for") > 0;
    program_free(&only.launcher);
    double took = runtime_now_milliseconds() - since;
    printf("ordinary-close: the window closed after %.0f ms\n", took);
    CHECK(took < ORDINARY_CLOSE_MILLISECONDS);
    CHECK(!is_told_waiting);
    end_world(&world);
}

/**
 * The provider begins to leave only after the launch is gone, so nobody sees whether it does; the next window is told
 * nothing of it.
 */
static void a_provider_nobody_waits_for_ends_itself_when_it_hangs(const char *label, const char *milliseconds,
                                                              int saves) {
    host_world world;
    window windows[2];
    install_session_world(&world, label);
    open_window(&world, &windows[0], "one");
    long provider = layer_pid(&world, PROVIDER_IDENTITY);
    tell_plugin(&world, PROVIDER, "leave", milliseconds);
    close_window(&world, &windows[0]);
    expect_left_unwatched(&world, "activations.txt", provider, saves);
    stop_telling(&world, PROVIDER, "leave");
    open_window(&world, &windows[1], "two");
    expect_told(&windows[1], PROVIDER, 0, "the window after one that hung");
    close_window(&world, &windows[1]);
    end_world(&world);
}

/** @implNote On a busy machine it may have left before it is stopped, which shows nothing, so it is tried again. */
static void a_provider_that_hangs_once_ready_goes_with_the_last_window(void) {
    static const char *const LABELS[] = {"hung-once-ready", "hung-while-leaving"};
    for (int how = STILL_NAMED; how <= NAMED_BY_NOBODY; how++) {
        int hung = 0;
        for (int time = 0; !hung && time < LEAVING_TRIES; time++) {
            hung = a_hanging_provider_goes_with_the_last_window(LABELS[how], (leaving)how);
        }
        CHECK(hung);
    }
}

/** It needs longer than a launch waits, and comes in while the window is open. */
static void a_slow_provider_comes_in_later(void) {
    host_world world;
    window only;
    install_session_world(&world, "only-slow");
    tell_plugin(&world, PROVIDER, "slow", "12000");
    open_reachable(&world, &only, "one");
    expect_told(&only, "was not ready within 10 seconds", 1, "the window says what it goes on without");
    double since = runtime_now_milliseconds();
    long process = 0;
    while (!reaches_the_provider(&process) && runtime_now_milliseconds() - since < CRASHING_MILLISECONDS) {
        runtime_pause_milliseconds(50);
    }
    CHECK(reaches_the_provider(&process));
    printf("a provider that takes 12 s: the window opened after %.0f ms and had it %.0f ms later\n", only.started_after,
           runtime_now_milliseconds() - since);
    close_window(&world, &only);
    end_world(&world);
}

static void no_hanging_provider_keeps_a_window_shut(void) {
    static const session_shape shapes[] = {
        {"needed", 1, 0, 0}, {"optional", 1, 0, 1}, {"two", 2, 0, 0}, {"beside-healthy", 1, 1, 0}};
    static const char *const kinds[] = {"load", "slow"};
    for (size_t index = 0; index < sizeof shapes / sizeof *shapes; index++) {
        for (int turn = 0; turn < 2; turn++) {
            a_window_opens_beside_providers_that_hang(&shapes[index], turn);
        }
    }
    for (int index = 0; index < 2; index++) {
        char label[64];
        snprintf(label, sizeof label, "refused-%s", kinds[index]);
        a_refused_launch_leaves_no_hanging_layer(kinds[index], label);
        snprintf(label, sizeof label, "interrupted-%s", kinds[index]);
        an_interrupted_launch_leaves_no_hanging_layer(kinds[index], label);
        snprintf(label, sizeof label, "left-%s", kinds[index]);
        the_next_launch_ends_a_hanging_layer_left_behind(kinds[index], label);
    }
    a_slow_provider_comes_in_later();
}

/** RLIMIT_NPROC, by which threads are denied, counts them on Linux alone; elsewhere it counts processes. */
#if defined(__linux__)
#define CAN_DENY_THREADS 1
/** The limit binds no root, so what it stages is told apart and left out there. */
static int is_denied_nothing(void) {
    int is_root = geteuid() == 0;
    if (is_root) {
        fputs("threads can be denied to no root, so what needs that is left out\n", stderr);
    }
    return is_root;
}
#else
#define CAN_DENY_THREADS 0
#endif

/** Enough for a layer that is ready to have looked at who holds it. */
#define FIRST_TURN_MILLISECONDS 500
/** How long another launch holds the lock of one that has 9 seconds, so they run out before a slow layer is ready. */
#define LOCKED_MILLISECONDS 7500
/** The 30 seconds of a session of three layers, and what noticing and ending take beside them. */
#define HUNG_REPAIR_MILLISECONDS 50000

/** Has window reach the provider within milliseconds, answering after how long it did. */
static double reached_after(const char *what, double milliseconds) {
    double since = runtime_now_milliseconds();
    long process = 0;
    while (!reaches_the_provider(&process) && runtime_now_milliseconds() - since < milliseconds) {
        runtime_pause_milliseconds(50);
    }
    double after = runtime_now_milliseconds() - since;
    if (after >= milliseconds) {
        fprintf(stderr, "%s: the provider was not there after %.0f ms\n", what, after);
        check_failures++;
    }
    return after;
}

/** Whether a provider gets ready a moment before or after the window stops waiting for it, the window opens. */
static void a_provider_ready_at_the_last_moment_shuts_no_window(void) {
    host_world world;
    window only;
    int whole = 0;
    int without = 0;
    install_session_world(&world, "last-moment");
    world.ready_timeout = SHORT_WAIT;
    for (int slow = SHORT_WAIT_MILLISECONDS - 300; slow <= SHORT_WAIT_MILLISECONDS + 300; slow += 20) {
        char milliseconds[16];
        char tag[32];
        long process = 0;
        snprintf(milliseconds, sizeof milliseconds, "%d", slow);
        snprintf(tag, sizeof tag, "after-%d", slow);
        tell_plugin(&world, PROVIDER, "slow", milliseconds);
        double since = runtime_now_milliseconds();
        start_window(&world, &only, tag);
        CHECK(has_application(&world, &only, since));
        int reached = reaches_the_provider(&process);
        whole += reached;
        without += !reached;
        close_window(&world, &only);
        gone_within(layer_pid(&world, LOADER_ID), END_MILLISECONDS);
        gone_within(layer_pid(&world, PROVIDER_IDENTITY), END_MILLISECONDS);
    }
    printf("providers ready at about the last moment: %d windows had it at once, %d later\n", whole, without);
    finish_world(&world);
}

static int is_ready(const host_world *world, const char *identity) {
    char rest[256];
    snprintf(rest, sizeof rest, "processes/%s.ready.json", identity);
    cJSON *record = json_in(world->base.state, rest);
    int ready = record != NULL && !cJSON_IsTrue(cJSON_GetObjectItemCaseSensitive(record, "planned"));
    cJSON_Delete(record);
    return ready;
}

/**
 * A provider that is ready after slow milliseconds and then answers nobody: the window opens without it, told why, and
 * has it once it answers.
 *
 * @implNote The front door's library loads slowly, so the provider stands still before anybody connects to it, but not
 * in its first turn, whose lock would hold the launch up too. One that has not said for long that it runs is ended as
 * the window goes on without it, and started again.
 */
static void a_provider_ready_late_and_silent_shuts_no_window(const char *label, const char *wait, const char *slow,
                                                             const char *why) {
    host_world world;
    window only;
    install_session_world(&world, label);
    world.ready_timeout = wait;
    tell_plugin(&world, PROVIDER, "slow", slow);
    tell_plugin(&world, CONSUMER, "load", "3000");
    double since = runtime_now_milliseconds();
    start_window(&world, &only, "one");
    while (!is_ready(&world, PROVIDER_IDENTITY) && runtime_now_milliseconds() - since < START_TIMEOUT) {
        runtime_pause_milliseconds(2);
    }
    runtime_pause_milliseconds(FIRST_TURN_MILLISECONDS);
    long silent = layer_pid(&world, PROVIDER_IDENTITY);
    hold_still(silent, 1);
    CHECK(has_application(&world, &only, since));
    printf("%s: the window opened after %.0f ms\n", label, only.started_after);
    expect_told(&only, why, 1, "why the window goes on without the provider");
    (void)hold_met_process(silent, 0);
    stop_telling(&world, CONSUMER, "load");
    reached_after(label, 2 * REPAIR_MILLISECONDS);
    close_window(&world, &only);
    end_world(&world);
}

/** Has the provider import from a third one, so the front door waits for the one and that for the other. */
static void install_chain(host_world *world, const char *label) {
    const char *extra[] = {"--plugin", THIRD_PROVIDER, NULL};
    install_session_world(world, label);
    list_numbers_plugin(world, PROVIDER, "1.0.1", SECOND_LANGUAGE,
                        "{\"provides\": [\"session.numbers\"], \"consumes\": [\"session.numbers\"]}");
    list_numbers_plugin(world, THIRD_PROVIDER, "1.0.0", THIRD_LANGUAGE, PROVIDES_NUMBERS);
    list_c_host_program_as(world, THIRD_LANGUAGE);
    write_catalog(&world->base);
    CHECK(world_install(world, extra, world->bin) == 0);
    CHECK(world_install(world, NULL, world->bin) == 0);
    world->ready_timeout = SHORT_WAIT;
}

/** Neither the slow one nor the one that waits for it did anything wrong, so neither is ended. */
static void a_layer_that_waits_for_a_slow_one_is_not_ended(void) {
    host_world world;
    window only;
    session_shape both = {"chain", 2, 0, 0};
    install_chain(&world, "chain");
    tell_plugin(&world, THIRD_PROVIDER, "slow", "4500");
    double since = runtime_now_milliseconds();
    start_window(&world, &only, "one");
    CHECK(has_application(&world, &only, since));
    reached_after("chain", REPAIR_MILLISECONDS);
    runtime_pause_milliseconds(2 * NOTED_MILLISECONDS);
    CHECK(starts_of(&world, PROVIDER) == 1);
    CHECK(starts_of(&world, THIRD_PROVIDER) == 1);
    close_window(&world, &only);
    end_shape(&world, &both);
    expect_no_socket_left(&world);
    finish_world(&world);
}

/** One that can do without what it waits for comes in without it long before that is given up, nothing held against it. */
static void a_layer_goes_on_without_a_stuck_one_it_can_do_without(void) {
    host_world world;
    window only;
    session_shape both = {"chain-stuck", 2, 0, 0};
    install_chain(&world, "chain-stuck");
    world.ready_timeout = "2500";
    tell_plugin(&world, THIRD_PROVIDER, "slow", HANGING_FOR);
    double since = runtime_now_milliseconds();
    start_window(&world, &only, "one");
    CHECK(has_application(&world, &only, since));
    reached_after("beside a stuck one", 2 * REPAIR_MILLISECONDS);
    long stuck_ones[MOST_HUNG];
    CHECK(hung_processes(&world, THIRD_PROVIDER, stuck_ones, MOST_HUNG) == 1 && is_met_running(stuck_ones[0]));
    cJSON *wire = json_in(world.base.state, "wire/" LOADER_ID ".json");
    cJSON *repairs = cJSON_GetObjectItemCaseSensitive(wire, "repairs");
    cJSON *waited = cJSON_GetObjectItemCaseSensitive(repairs, SECOND_LANGUAGE);
    cJSON *stuck = cJSON_GetObjectItemCaseSensitive(repairs, THIRD_LANGUAGE);
    CHECK(cJSON_GetArraySize(cJSON_GetObjectItemCaseSensitive(waited, "ends")) == 0);
    CHECK(cJSON_GetArraySize(cJSON_GetObjectItemCaseSensitive(stuck, "ends")) == 0);
    cJSON_Delete(wire);
    close_window(&world, &only);
    end_shape(&world, &both);
    finish_world(&world);
}

/** Two windows wait for a provider that starts slowly: whichever closes, it goes on starting for the other. */
static void closing_one_window_leaves_the_other_its_provider(int closed) {
    host_world world;
    window windows[2];
    long process = 0;
    install_session_world(&world, closed == 0 ? "first-closed" : "second-closed");
    world.ready_timeout = SHORT_WAIT;
    open_window(&world, &windows[0], "one");
    tell_plugin(&world, PROVIDER, "slow", "9000");
    kill_pid(layer_pid(&world, PROVIDER_IDENTITY));
    await_hung_processes(&world, PROVIDER, 1);
    open_reachable(&world, &windows[1], "two");
    CHECK(!reaches_the_provider(&process));
    close_window(&world, &windows[closed]);
    double after = reached_after("one of two windows closed", REPAIR_MILLISECONDS);
    if (closed == 0) {
        CHECK(awaits_told(&windows[1], "has " PROVIDER " now", NOTED_MILLISECONDS + REPAIR_MILLISECONDS));
    }
    CHECK(starts_of(&world, PROVIDER) == 2);
    printf("window %d closed: the other had its provider %.0f ms later\n", closed + 1, after);
    close_window(&world, &windows[!closed]);
    end_world(&world);
}

/** Windows closed before the provider is there say nothing about it, however many there are. */
static void a_slow_provider_is_never_given_up_for_short_windows(void) {
    host_world world;
    window each;
    install_session_world(&world, "short-windows");
    world.ready_timeout = SHORT_WAIT;
    tell_plugin(&world, PROVIDER, "slow", "6000");
    for (int index = 0; index < 6; index++) {
        char tag[32];
        snprintf(tag, sizeof tag, "short-%d", index);
        open_reachable(&world, &each, tag);
        expect_told(&each, GIVEN_UP, 0, "it did nothing wrong");
        expect_told(&each, "ended", 0, "it did not end by itself");
        close_window(&world, &each);
        CHECK(gone_within(layer_pid(&world, LOADER_ID), END_MILLISECONDS));
    }
    open_reachable(&world, &each, "long");
    reached_after("after six short windows", REPAIR_MILLISECONDS);
    close_window(&world, &each);
    end_world(&world);
}

/** One that never gets ready is ended after six times as long, tried again, and given up after the fourth end. */
static void a_stuck_provider_is_ended_and_given_up(const char *kind) {
    host_world world;
    window only;
    install_session_world(&world, kind);
    world.ready_timeout = "2500";
    tell_plugin(&world, PROVIDER, kind, HANGING_FOR);
    open_reachable(&world, &only, "one");
    expect_told(&only, "was not ready within 2.5 seconds", 1, "the window says what it goes on without");
    CHECK(awaits_told(&only, GIVEN_UP, 2 * CRASHING_MILLISECONDS));
    expect_told(&only, "was not ready within 15 seconds", 1, "why it is given up");
    long pids[MOST_HUNG];
    CHECK(hung_processes(&world, PROVIDER, pids, MOST_HUNG) == MOST_STARTS);
    expect_no_hung_process(&world, PROVIDER, kind);
    CHECK(is_reachable());
    close_window(&world, &only);
    end_world(&world);
}

/** The ends noted of the provider's layer. */
static int ends_of_provider(const host_world *world) {
    cJSON *wire = json_in(world->base.state, "wire/" LOADER_ID ".json");
    const cJSON *repairs = cJSON_GetObjectItemCaseSensitive(wire, "repairs");
    int ends = cJSON_GetArraySize(
        cJSON_GetObjectItemCaseSensitive(cJSON_GetObjectItemCaseSensitive(repairs, SECOND_LANGUAGE), "ends"));
    cJSON_Delete(wire);
    return ends;
}

/** Opens a window whose provider is ready and then stands still, so the front door is answered nothing; its process. */
static long open_beside_a_silent_provider(host_world *world, window *only) {
    tell_plugin(world, CONSUMER, "load", "4000");
    double since = runtime_now_milliseconds();
    start_window(world, only, "one");
    while (starts_of(world, PROVIDER) == 0 && runtime_now_milliseconds() - since < START_TIMEOUT) {
        runtime_pause_milliseconds(10);
    }
    runtime_pause_milliseconds(1000);
    long silent = layer_pid(world, PROVIDER_IDENTITY);
    hold_still(silent, 1);
    stop_telling(world, CONSUMER, "load");
    CHECK(has_application(world, only, since));
    expect_told(only, "could not be reached", 1, "why the window goes on without it");
    CHECK(is_met_running(silent));
    CHECK(ends_of_provider(world) == 0);
    printf("a provider that answers no connection: the window opened after %.0f ms\n", only->started_after);
    return silent;
}

/**
 * The launch's time runs out, most of it lost to another launch, while one provider is starting and not late yet: the
 * one that is ready stays, as does the other.
 */
static void a_provider_that_answers_never_pays_for_a_late_one(void) {
    host_world world;
    window only;
    spisor_lock *lock = NULL;
    long process = 0;
    install_two_providers(&world, "two-providers");
    char *path = runtime_joined(world.base.state, "processes/" LOADER_ID ".launch.lock");
    CHECK(spisor_make_directories(world.base.state) == SPISOR_OK);
    char *folder = runtime_joined(world.base.state, "processes");
    CHECK(spisor_make_directories(folder) == SPISOR_OK && spisor_lock_file(path, &lock) == SPISOR_OK);
    tell_plugin(&world, THIRD_PROVIDER, "slow", "2500");
    double since = runtime_now_milliseconds();
    start_window(&world, &only, "one");
    runtime_pause_milliseconds(LOCKED_MILLISECONDS);
    spisor_unlock(lock);
    CHECK(has_application(&world, &only, since));
    printf("one provider late, one there: the window opened after %.0f ms\n", only.started_after);
    CHECK(reaches_the_provider(&process));
    expect_told(&only, "goes on for now without", 0, "both providers are well");
    CHECK(starts_of(&world, PROVIDER) == 1 && starts_of(&world, THIRD_PROVIDER) == 1);
    CHECK(only.started_after > LOCKED_MILLISECONDS + 2500);
    close_window(&world, &only);
    end_world(&world);
    spisor_memory_release(folder);
    spisor_memory_release(path);
}

/** The front door takes longer than the launch's time by itself: the window opens with the provider all the same. */
static void a_front_door_slow_by_itself_costs_no_provider(void) {
    host_world world;
    window only;
    long process = 0;
    install_session_world(&world, "slow-front");
    world.ready_timeout = SHORT_WAIT;
    tell_plugin(&world, CONSUMER, "load", "8000");
    double since = runtime_now_milliseconds();
    start_window(&world, &only, "one");
    CHECK(has_application(&world, &only, since));
    printf("a front door slow by itself: the window opened after %.0f ms\n", only.started_after);
    CHECK(reaches_the_provider(&process));
    expect_told(&only, "goes on for now without", 0, "the provider is well");
    CHECK(starts_of(&world, PROVIDER) == 1 && starts_of(&world, CONSUMER) == 1);
    close_window(&world, &only);
    end_world(&world);
}

/** The same beside two providers and with the product's own times, where the launch has 30 seconds. */
static void a_front_door_slow_beside_two_providers_opens(void) {
    host_world world;
    window only;
    long process = 0;
    install_two_providers(&world, "slow-front-of-three");
    world.ready_timeout = NULL;
    tell_plugin(&world, CONSUMER, "load", "24000");
    double since = runtime_now_milliseconds();
    start_window(&world, &only, "one");
    CHECK(has_application(&world, &only, since));
    printf("a front door slow beside two providers: the window opened after %.0f ms\n", only.started_after);
    CHECK(reaches_the_provider(&process));
    expect_told(&only, "goes on for now without", 0, "the providers are well");
    close_window(&world, &only);
    end_world(&world);
}

/** An open window's front door ends, and the one started in its place hangs: that is ended too, and another serves. */
static void a_front_door_that_hangs_as_it_is_repaired_is_ended(void) {
    host_world world;
    window only;
    install_two_providers(&world, "hanging-repair");
    world.ready_timeout = NULL;
    open_window(&world, &only, "one");
    long ended = layer_pid(&world, LOADER_ID);
    tell_plugin(&world, CONSUMER, "load", HANGING_FOR);
    kill_pid(ended);
    double since = runtime_now_milliseconds();
    long hanging = ended;
    while ((hanging == ended || hanging == 0) && runtime_now_milliseconds() - since < REPAIR_MILLISECONDS) {
        runtime_pause_milliseconds(50);
        hanging = layer_pid(&world, LOADER_ID);
    }
    CHECK(hanging != ended && hanging != 0);
    CHECK(gone_within(hanging, HUNG_REPAIR_MILLISECONDS));
    printf("a front door hung as it was repaired: ended after %.0f ms\n", runtime_now_milliseconds() - since);
    stop_if_alive(hanging);
    stop_telling(&world, CONSUMER, "load");
    reached_after("a front door that hung", HUNG_REPAIR_MILLISECONDS);
    close_window(&world, &only);
    end_world(&world);
}

/** The front door never gets ready: the error names it and not the provider, which did nothing wrong. */
static void a_front_door_that_hangs_is_named_as_what_failed(void) {
    host_world world;
    window only;
    install_session_world(&world, "hanging-front");
    world.ready_timeout = SHORT_WAIT;
    tell_plugin(&world, CONSUMER, "load", HANGING_FOR);
    double since = runtime_now_milliseconds();
    start_window(&world, &only, "one");
    CHECK(!has_application(&world, &only, since));
    printf("a front door that hangs: the launch answered after %.0f ms\n", only.started_after);
    CHECK(launcher_answer(&only) == 1);
    expect_contains(only.launcher.err, "the front door of " LOADER_ID " did not become ready within 13 seconds",
                    "the front door that hangs");
    CHECK(strstr(only.launcher.err, PROVIDER) == NULL);
    CHECK(ends_of_provider(&world) == 0);
    program_free(&only.launcher);
    stop_telling(&world, CONSUMER, "load");
    end_world(&world);
}

/** Two windows wait for one front door that is replaced as it still starts: both open. */
static void a_second_window_opens_when_the_front_door_it_waits_for_is_ended(void) {
    host_world world;
    window windows[2];
    install_session_world(&world, "ended-front");
    world.ready_timeout = SHORT_WAIT;
    tell_plugin(&world, PROVIDER, "slow", HANGING_FOR);
    double since = runtime_now_milliseconds();
    start_window(&world, &windows[0], "one");
    runtime_pause_milliseconds(1000);
    start_window(&world, &windows[1], "two");
    long replaced = await_holders(&world, LOADER_ID, 2);
    CHECK(has_application(&world, &windows[0], since) && has_application(&world, &windows[1], since));
    CHECK(gone_within(replaced, STOP_ALLOWANCE));
    printf("two windows and a front door that is ended: opened after %.0f and %.0f ms\n", windows[0].started_after,
           windows[1].started_after);
    CHECK(is_reachable());
    long front = layer_pid(&world, LOADER_ID);
    CHECK(front != 0 && front != replaced && is_met_running(front));
    stop_telling(&world, PROVIDER, "slow");
    reached_after("two windows without their provider", 3 * REPAIR_MILLISECONDS);
    close_window(&world, &windows[0]);
    CHECK(is_reachable());
    close_window(&world, &windows[1]);
    end_world(&world);
}

/** One sign may be a busy machine's: the provider is left out, asked again, and there as soon as it answers. */
static void a_provider_that_was_only_slow_to_answer_is_not_ended(void) {
    host_world world;
    window only;
    install_session_world(&world, "slow-to-answer");
    long silent = open_beside_a_silent_provider(&world, &only);
    hold_still(silent, 0);
    reached_after("a provider that answers again", 2 * REPAIR_MILLISECONDS);
    CHECK(starts_of(&world, PROVIDER) == 1);
    CHECK(ends_of_provider(&world) == 0);
    close_window(&world, &only);
    end_world(&world);
}

/** It says it lives, but has no thread for a connection: ended the second time the front door asks in vain. */
static void a_provider_that_answers_no_connection_twice_is_started_again(void) {
#if CAN_DENY_THREADS
    if (is_denied_nothing()) {
        return;
    }
    host_world world;
    window only;
    install_session_world(&world, "unreached");
    tell_plugin(&world, CONSUMER, "load", "4000");
    tell_plugin(&world, PROVIDER, "starve", "2000");
    double since = runtime_now_milliseconds();
    start_window(&world, &only, "one");
    CHECK(has_application(&world, &only, since));
    long deaf = layer_pid(&world, PROVIDER_IDENTITY);
    expect_told(&only, "could not be reached", 1, "why the window goes on without it");
    CHECK(starts_of(&world, PROVIDER) == 1);
    CHECK(ends_of_provider(&world) == 0);
    stop_telling(&world, CONSUMER, "load");
    CHECK(gone_within(deaf, 2 * REPAIR_MILLISECONDS));
    stop_telling(&world, PROVIDER, "starve");
    reached_after("a provider that answered no connection", REPAIR_MILLISECONDS);
    CHECK(starts_of(&world, PROVIDER) == 2);
    CHECK(ends_of_provider(&world) == 1);
    close_window(&world, &only);
    end_world(&world);
#else
    fputs("a_provider_that_answers_no_connection_twice: staged on Linux, which counts threads as processes\n", stderr);
#endif
}

/** An open window has its front door started again beside a silent provider: that is not given up for it. */
static void a_provider_that_answers_no_connection_costs_no_front_door(void) {
    host_world world;
    window only;
    install_session_world(&world, "unreached-later");
    open_window(&world, &only, "one");
    long silent = layer_pid(&world, PROVIDER_IDENTITY);
    tell_plugin(&world, CONSUMER, "load", "2000");
    kill_pid(layer_pid(&world, LOADER_ID));
    hold_still(silent, 1);
    CHECK(gone_within(silent, 3 * REPAIR_MILLISECONDS));
    stop_telling(&world, CONSUMER, "load");
    reached_after("a provider silent for a new front door", 2 * REPAIR_MILLISECONDS);
    CHECK(starts_of(&world, PROVIDER) == 2);
    expect_told(&only, "lost its plugins", 0, "the front door did nothing wrong");
    close_window(&world, &only);
    end_world(&world);
}

/** The front door has no thread to connect with: the provider is well, so it is neither ended nor counted for that. */
static void a_front_door_without_threads_costs_no_provider(void) {
#if CAN_DENY_THREADS
    if (is_denied_nothing()) {
        return;
    }
    host_world world;
    window only;
    install_session_world(&world, "no-threads");
    tell_plugin(&world, CONSUMER, "starve", "0");
    double since = runtime_now_milliseconds();
    start_window(&world, &only, "one");
    CHECK(has_application(&world, &only, since));
    expect_told(&only, "could not be reached", 1, "why the window goes on without it");
    long provider = layer_pid(&world, PROVIDER_IDENTITY);
    stop_telling(&world, CONSUMER, "starve");
    reached_after("a front door that has threads again", 2 * REPAIR_MILLISECONDS);
    CHECK(is_met_running(provider));
    CHECK(starts_of(&world, PROVIDER) == 1);
    CHECK(ends_of_provider(&world) == 0);
    close_window(&world, &only);
    end_world(&world);
#else
    fputs("a_front_door_without_threads_costs_no_provider: staged on Linux, which counts threads as processes\n", stderr);
#endif
}

#if CAN_DENY_THREADS

/** Waits until a front door says that the provider did not answer it. */
static void await_miss(const host_world *world) {
    double since = runtime_now_milliseconds();
    int missed = 0;
    while (!missed && runtime_now_milliseconds() - since < 2 * REPAIR_MILLISECONDS) {
        cJSON *record = json_in(world->base.state, "processes/" LOADER_ID ".ready.json");
        const cJSON *session = cJSON_GetObjectItemCaseSensitive(record, "session");
        missed = cJSON_GetArraySize(cJSON_GetObjectItemCaseSensitive(session, "unreached")) > 0;
        cJSON_Delete(record);
        runtime_pause_milliseconds(10);
    }
    CHECK(missed);
}

/** The provider was never ended and is there again. */
static void expect_untouched(const host_world *world, long provider, const char *what) {
    reached_after(what, 2 * REPAIR_MILLISECONDS);
    CHECK(is_met_running(provider));
    CHECK(starts_of(world, PROVIDER) == 1);
    CHECK(ends_of_provider(world) == 0);
}

/** What the front door lacked once and what the provider missed once are no two misses of the provider. */
static void a_lack_of_the_front_door_is_no_miss_of_the_provider(void) {
    if (is_denied_nothing()) {
        return;
    }
    host_world world;
    window only;
    install_session_world(&world, "lack-and-miss");
    tell_plugin(&world, CONSUMER, "starve", "0");
    tell_plugin(&world, PROVIDER, "starve", "1000");
    double since = runtime_now_milliseconds();
    start_window(&world, &only, "one");
    CHECK(has_application(&world, &only, since));
    long provider = layer_pid(&world, PROVIDER_IDENTITY);
    stop_telling(&world, CONSUMER, "starve");
    await_miss(&world);
    stop_telling(&world, PROVIDER, "starve");
    expect_untouched(&world, provider, "a provider that missed once after the front door's lack");
    close_window(&world, &only);
    end_world(&world);
}

/** Two single misses with good service in between are two first signs. */
static void a_provider_that_served_starts_its_misses_anew(void) {
    if (is_denied_nothing()) {
        return;
    }
    host_world world;
    window only;
    install_session_world(&world, "miss-serve-miss");
    tell_plugin(&world, CONSUMER, "load", "3000");
    tell_plugin(&world, PROVIDER, "starve", "1000");
    double since = runtime_now_milliseconds();
    start_window(&world, &only, "one");
    CHECK(has_application(&world, &only, since));
    long provider = layer_pid(&world, PROVIDER_IDENTITY);
    stop_telling(&world, CONSUMER, "load");
    stop_telling(&world, PROVIDER, "starve");
    expect_untouched(&world, provider, "a provider that missed once");
    runtime_pause_milliseconds(2 * NOTED_MILLISECONDS);
    tell_plugin(&world, PROVIDER, "starve", "1");
    runtime_pause_milliseconds(200);
    kill_pid(layer_pid(&world, LOADER_ID));
    await_miss(&world);
    stop_telling(&world, PROVIDER, "starve");
    expect_untouched(&world, provider, "a provider that missed once more, long after");
    close_window(&world, &only);
    end_world(&world);
}

#endif

/** The misses of a provider that serves are forgotten though another layer is started again all the while. */
static void a_miss_is_forgotten_beside_a_layer_under_repair(void) {
    host_world world;
    window only;
    session_shape shape = {"miss-beside", 1, 1, 0};
    install_shape(&world, &shape, 0);
    open_reachable(&world, &only, "one");
    for (int index = 0; index < 2; index++) {
        long ended = pid_beside(&world, 1);
        kill_pid(ended);
        CHECK(gone_within(ended, STOP_ALLOWANCE));
        if (index == 0) {
            double since = runtime_now_milliseconds();
            while (pid_beside(&world, 1) == ended && runtime_now_milliseconds() - since < REPAIR_MILLISECONDS) {
                runtime_pause_milliseconds(50);
            }
            CHECK(is_reachable());
            runtime_pause_milliseconds(3 * NOTED_MILLISECONDS);
        }
    }
    runtime_pause_milliseconds(NOTED_MILLISECONDS);
    cJSON *wire = json_in(world.base.state, "wire/" LOADER_ID ".json");
    cJSON *repairs = cJSON_GetObjectItemCaseSensitive(wire, "repairs");
    cJSON *other = cJSON_GetObjectItemCaseSensitive(repairs, THIRD_LANGUAGE);
    check_text(text_at(other, "state"), "again", "the other layer is under repair");
    cJSON_DeleteItemFromObjectCaseSensitive(repairs, SECOND_LANGUAGE);
    cJSON *missed = cJSON_AddObjectToObject(repairs, SECOND_LANGUAGE);
    cJSON_AddItemToArray(cJSON_AddArrayToObject(missed, "missed"), cJSON_CreateNumber(runtime_now_milliseconds()));
    char *text = cJSON_PrintUnformatted(wire);
    write_in(world.base.state, "wire/" LOADER_ID ".json", text);
    runtime_pause_milliseconds(NOTED_MILLISECONDS);
    cJSON *later = json_in(world.base.state, "wire/" LOADER_ID ".json");
    repairs = cJSON_GetObjectItemCaseSensitive(later, "repairs");
    check_text(text_at(cJSON_GetObjectItemCaseSensitive(repairs, THIRD_LANGUAGE), "state"), "again", "and still is");
    CHECK(!cJSON_HasObjectItem(cJSON_GetObjectItemCaseSensitive(repairs, SECOND_LANGUAGE), "missed"));
    cJSON_free(text);
    cJSON_Delete(later);
    cJSON_Delete(wire);
    close_window(&world, &only);
    end_shape(&world, &shape);
    finish_world(&world);
}

static void no_provider_the_front_door_cannot_reach_shuts_a_window(void) {
    a_miss_is_forgotten_beside_a_layer_under_repair();
#if CAN_DENY_THREADS
    a_lack_of_the_front_door_is_no_miss_of_the_provider();
    a_provider_that_served_starts_its_misses_anew();
#endif
    a_provider_that_was_only_slow_to_answer_is_not_ended();
    a_provider_that_answers_no_connection_twice_is_started_again();
    a_provider_that_answers_no_connection_costs_no_front_door();
    a_front_door_without_threads_costs_no_provider();
}

#define LONG_ANSWER_MILLISECONDS 20000

/** Waits for the answer to what was asked over running, 20 seconds long, and expects it whole. */
static void expect_long_answer(socket_handle running, const char *what) {
    char text[64] = "";
    if (!hears(running, text, sizeof text) || strncmp(text, "40000 ", 6) != 0) {
        fprintf(stderr, "%s: the running answer was cut, \"%s\"\n", what, text);
        check_failures++;
    }
}

/** A user's first prompt runs through the provider that is there while the slow one gets ready: it is answered whole. */
static void a_late_provider_cuts_no_running_answer(void) {
    host_world world;
    window only;
    long process = 0;
    session_shape shape = {"late-answer", 1, 1, 0};
    install_shape(&world, &shape, 0);
    world.ready_timeout = SHORT_WAIT;
    tell_plugin(&world, PROVIDER, "slow", "5000");
    open_reachable(&world, &only, "one");
    CHECK(starts_of(&world, PROVIDER) == 1);
    long front = layer_pid(&world, LOADER_ID);
    socket_handle running = asks("20000 other\n");
    double since = runtime_now_milliseconds();
    runtime_pause_milliseconds(LONG_ANSWER_MILLISECONDS / 2);
    CHECK(layer_pid(&world, LOADER_ID) == front);
    CHECK(is_doubled("21 other\n", &process));
    expect_long_answer(running, "a late provider");
    printf("a late provider: the running answer took %.0f ms\n", runtime_now_milliseconds() - since);
    CHECK(awaits_told(&only, "has " PROVIDER " now", REPAIR_MILLISECONDS));
    CHECK(repaired_after() >= 0);
    close_window(&world, &only);
    end_shape(&world, &shape);
    finish_world(&world);
}

/** A window opened right after a provider ended does not cut what another one answers the window that is open. */
static void a_window_that_opens_cuts_no_running_answer(void) {
    host_world world;
    window windows[2];
    session_shape shape = {"open-answer", 1, 1, 0};
    install_shape(&world, &shape, 0);
    open_reachable(&world, &windows[0], "one");
    long ended = pid_beside(&world, 0);
    socket_handle running = asks("20000 other\n");
    runtime_pause_milliseconds(500);
    kill_pid(ended);
    CHECK(gone_within(ended, STOP_ALLOWANCE));
    open_reachable(&world, &windows[1], "two");
    expect_long_answer(running, "a window opened after an end");
    close_window(&world, &windows[1]);
    CHECK(repaired_after() >= 0);
    close_window(&world, &windows[0]);
    end_shape(&world, &shape);
    finish_world(&world);
}

/** One the front door can do without joins as any other, once nobody is connected, and the window is told of both. */
static void a_late_provider_nobody_has_to_have_joins_in_a_pause(void) {
    host_world world;
    window only;
    long process = 0;
    session_shape shape = {"late-optional", 1, 0, 1};
    install_shape(&world, &shape, 0);
    world.ready_timeout = SHORT_WAIT;
    tell_plugin(&world, PROVIDER, "slow", "5000");
    open_reachable(&world, &only, "one");
    expect_told(&only, "was not ready within 3 seconds", 1, "why the window goes on without it");
    socket_handle running = asks("20000 own\n");
    CHECK(awaits_told(&only, "joins at the next pause", REPAIR_MILLISECONDS));
    expect_long_answer(running, "a late provider nobody has to have");
    CHECK(awaits_told(&only, "has " PROVIDER " now", REPAIR_MILLISECONDS));
    CHECK(is_doubled("21 other\n", &process));
    CHECK(starts_of(&world, PROVIDER) == 1);
    close_window(&world, &only);
    end_shape(&world, &shape);
    finish_world(&world);
}

/** Opens a window without the provider, which is ready 5 seconds after its start and then waits for a pause. */
static void open_without_late(host_world *world, window *only) {
    world->ready_timeout = SHORT_WAIT;
    tell_plugin(world, PROVIDER, "slow", "5000");
    open_reachable(world, only, "one");
}

static void close_shape(host_world *world, window *only, const session_shape *shape) {
    close_window(world, only);
    end_shape(world, shape);
    finish_world(world);
}

/** Some clients end their side of the connection once they asked, and read the answer after that. */
static void a_client_that_is_done_asking_gets_its_answer_whole(void) {
    host_world world;
    window only;
    session_shape shape = {"done-asking", 1, 1, 0};
    install_shape(&world, &shape, 0);
    open_without_late(&world, &only);
    socket_handle running = asks("20000 other\n");
#if defined(_WIN32)
    CHECK(shutdown(running, SD_SEND) == 0);
#else
    CHECK(shutdown(running, SHUT_WR) == 0);
#endif
    expect_long_answer(running, "a client that is done asking");
    CHECK(awaits_told(&only, "has " PROVIDER " now", REPAIR_MILLISECONDS));
    close_shape(&world, &only, &shape);
}

/**
 * Has the provider be ready for almost as long as an answer is waited for; again when a window wrote over it, until that
 * stays or the provider joined for it.
 *
 * @implNote In whole milliseconds: cJSON takes a text that is off by the last bit for the number, which is then never
 * found again.
 */
static void age_what_is_ready(const host_world *world, double milliseconds) {
    double since = runtime_now_milliseconds();
    double aged = 0;
    int stays = 0;
    int has_joined = 0;
    while (stays < 3 && !has_joined && runtime_now_milliseconds() - since < REPAIR_MILLISECONDS) {
        cJSON *wire = json_in(world->base.state, "wire/" LOADER_ID ".json");
        cJSON *repair = cJSON_GetObjectItemCaseSensitive(cJSON_GetObjectItemCaseSensitive(wire, "repairs"), SECOND_LANGUAGE);
        cJSON *ready = cJSON_GetObjectItemCaseSensitive(repair, "ready");
        has_joined = aged != 0 && wire != NULL && ready == NULL;
        aged = aged == 0 && ready != NULL ? floor(ready->valuedouble - milliseconds) : aged;
        stays = ready != NULL && ready->valuedouble == aged ? stays + 1 : 0;
        if (stays == 0 && ready != NULL) {
            cJSON_SetNumberValue(ready, aged);
            char *text = cJSON_PrintUnformatted(wire);
            write_in(world->base.state, "wire/" LOADER_ID ".json", text);
            cJSON_free(text);
        }
        cJSON_Delete(wire);
        runtime_pause_milliseconds(150);
    }
    CHECK(stays == 3 || has_joined);
}

/** The provider has waited for a pause for 10 minutes, the answer that runs then began seconds ago. */
static void a_young_answer_is_whole_however_long_a_provider_waits(void) {
    host_world world;
    window only;
    session_shape shape = {"never-pauses", 1, 1, 0};
    install_shape(&world, &shape, 0);
    open_without_late(&world, &only);
    socket_handle running = asks("20000 other\n");
    CHECK(awaits_told(&only, "joins at the next pause", REPAIR_MILLISECONDS));
    age_what_is_ready(&world, 10 * 60 * 1000.0 - 5000);
    expect_long_answer(running, "a young answer");
    CHECK(awaits_told(&only, "has " PROVIDER " now", REPAIR_MILLISECONDS));
    close_shape(&world, &only, &shape);
}

/** Nothing imports from it before it joined, so it leaves once nobody holds it, and another is started in its place. */
static void a_provider_that_leaves_before_it_joined_saves_its_state(void) {
    host_world world;
    window only;
    session_shape shape = {"leaves-unjoined", 1, 1, 0};
    install_shape(&world, &shape, 0);
    open_without_late(&world, &only);
    socket_handle running = asks("20000 other\n");
    CHECK(awaits_told(&only, "joins at the next pause", REPAIR_MILLISECONDS));
    long provider = layer_pid(&world, PROVIDER_IDENTITY);
    tell_plugin(&world, PROVIDER, "leave", LEAVES_LATE);
    let_go_of(&world, PROVIDER_IDENTITY);
    CHECK(gone_within(provider, 2 * REPAIR_MILLISECONDS));
    CHECK(has_saved(&world, PROVIDER));
    stop_telling(&world, PROVIDER, "leave");
    expect_long_answer(running, "beside a provider that leaves");
    CHECK(awaits_told(&only, "has " PROVIDER " now", 2 * REPAIR_MILLISECONDS));
    close_shape(&world, &only, &shape);
}

/** Somebody is always connected and none of them for long: the provider comes in all the same after 20 minutes. */
static void a_provider_does_not_wait_for_ever_for_a_pause(void) {
    host_world world;
    window only;
    session_shape shape = {"no-pause-for-ever", 1, 1, 0};
    install_shape(&world, &shape, 0);
    open_without_late(&world, &only);
    socket_handle running[8] = {asks("20000 other\n")};
    int asked = 1;
    int is_in = 0;
    CHECK(awaits_told(&only, "joins at the next pause", REPAIR_MILLISECONDS));
    age_what_is_ready(&world, 20 * 60 * 1000.0 - 3000);
    while (!is_in && asked < 8) {
        running[asked++] = asks("20000 other\n");
        is_in = awaits_told(&only, "has " PROVIDER " now", 5000);
    }
    CHECK(is_in);
    while (asked > 0) {
        char text[64];
        (void)hears(running[--asked], text, sizeof text);
    }
    close_shape(&world, &only, &shape);
}

/** Nobody can look at what the front door has open, so it is taken to answer. */
static void a_front_door_nobody_can_look_into_is_taken_to_answer(void) {
#if CAN_DENY_THREADS
    if (is_denied_nothing()) {
        return;
    }
    host_world world;
    window only;
    session_shape shape = {"hidden", 1, 1, 0};
    install_shape(&world, &shape, 0);
    tell_plugin(&world, CONSUMER, "hidden", "1");
    open_without_late(&world, &only);
    expect_long_answer(asks("20000 other\n"), "a front door nobody can look into");
    expect_told(&only, "joins at the next pause", 1, "what the provider waits for");
    close_shape(&world, &only, &shape);
#else
    fputs("a_front_door_nobody_can_look_into: staged on Linux, where a process can forbid it\n", stderr);
#endif
}

static void nothing_that_joins_cuts_a_running_answer(void) {
    a_client_that_is_done_asking_gets_its_answer_whole();
    a_young_answer_is_whole_however_long_a_provider_waits();
    a_provider_does_not_wait_for_ever_for_a_pause();
    a_front_door_nobody_can_look_into_is_taken_to_answer();
    a_late_provider_nobody_has_to_have_joins_in_a_pause();
    a_late_provider_cuts_no_running_answer();
    a_window_that_opens_cuts_no_running_answer();
}

static void a_late_provider_comes_in_once_it_is_ready(void) {
    a_layer_that_waits_for_a_slow_one_is_not_ended();
    a_layer_goes_on_without_a_stuck_one_it_can_do_without();
    closing_one_window_leaves_the_other_its_provider(0);
    closing_one_window_leaves_the_other_its_provider(1);
    a_slow_provider_is_never_given_up_for_short_windows();
    a_stuck_provider_is_ended_and_given_up("load");
    a_stuck_provider_is_ended_and_given_up("slow");
}

/** What takes a layer's program away: it is gone, it is no program any more, or nobody may run it. */
typedef enum taken_program { PROGRAM_MISSING, PROGRAM_BROKEN, PROGRAM_FORBIDDEN, TAKEN_PROGRAMS } taken_program;

static const char *const taken_names[TAKEN_PROGRAMS] = {"missing", "broken", "forbidden"};

/** The installed program of the provider beside the front door at index, freed. */
static char *program_beside(const host_world *world, int index) {
    char rest[256];
    snprintf(rest, sizeof rest, "bundles/%s-host/1.1.0/%s/" WEIVEL_HOST_FILE, providers[index].language,
             runtime_platform_key());
    return runtime_joined(world->base.cache, rest);
}

/** Forbids everyone to run or read the file, as a virus scanner does, or allows it again. */
static void forbid(const char *path, int forbidden) {
#if defined(_WIN32)
    char command[2048];
    snprintf(command, sizeof command, "icacls \"%s\" %s >NUL", path, forbidden ? "/deny *S-1-1-0:(RX)" : "/remove:d *S-1-1-0");
    CHECK(system(command) == 0);
#else
    char folder[2048];
    snprintf(folder, sizeof folder, "%s", path);
    *strrchr(folder, '/') = 0;
    CHECK(chmod(folder, forbidden ? 0 : 0700) == 0);
#endif
}

/** Same size as the program, so the check of the installed files passes and the system is what refuses it. */
static void break_program(const char *path) {
    FILE *file = fopen(path, "r+b");
    CHECK(file != NULL && fwrite("no program here", 1, 15, file) == 15);
    if (file != NULL) {
        fclose(file);
    }
}

static void take_program(const host_world *world, int index, taken_program how) {
    char *path = program_beside(world, index);
    char *kept = runtime_joined(world->base.root, "kept-program");
    copy_file(path, kept);
    if (how == PROGRAM_MISSING) {
        CHECK(remove(path) == 0);
    } else if (how == PROGRAM_BROKEN) {
        break_program(path);
    } else {
        forbid(path, 1);
    }
    spisor_memory_release(kept);
    spisor_memory_release(path);
}

static void give_program_back(const host_world *world, int index, taken_program how) {
    char *path = program_beside(world, index);
    char *kept = runtime_joined(world->base.root, "kept-program");
    if (how == PROGRAM_FORBIDDEN) {
        forbid(path, 0);
    } else {
        copy_file(kept, path);
    }
    spisor_memory_release(kept);
    spisor_memory_release(path);
}

static void expect_unstartable_named(const window *opened, const char *plugin) {
    CHECK(awaits_told(opened, plugin, REPAIR_MILLISECONDS));
    CHECK(awaits_told(opened, "did not start: ", REPAIR_MILLISECONDS));
    CHECK(awaits_told(opened, "spisor-host-test" EXECUTABLE_ENDING " update", REPAIR_MILLISECONDS));
}

/** A first launch, one of a new session, and one once the program is back. */
static void a_window_opens_though_a_program_cannot_be_started(const session_shape *shape, taken_program how) {
    host_world world;
    window windows[3];
    install_shape(&world, shape, (int)how);
    take_program(&world, 0, how);
    for (int index = 0; index < 2; index++) {
        open_reachable(&world, &windows[index], index == 0 ? "first" : "new-session");
        CHECK(windows[index].started_after < OPENING_MILLISECONDS);
        expect_unstartable_named(&windows[index], providers[0].plugin);
        if (shape->healthy) {
            CHECK(repaired_after() >= 0);
            expect_told(&windows[index], providers[1].plugin, 0, "the provider that works is not named");
        }
        close_window(&world, &windows[index]);
        end_shape(&world, shape);
    }
    CHECK(starts_of(&world, providers[0].plugin) == 0);
    give_program_back(&world, 0, how);
    open_reachable(&world, &windows[2], "back");
    long process = 0;
    CHECK(is_doubled("21 other\n", &process));
    expect_told(&windows[2], providers[0].plugin, 0, "it is there again");
    printf("%s, program %s: open after %.0f, %.0f and %.0f ms\n", shape->label, taken_names[how],
           windows[0].started_after, windows[1].started_after, windows[2].started_after);
    close_window(&world, &windows[2]);
    end_shape(&world, shape);
    expect_no_socket_left(&world);
    finish_world(&world);
}

/** Its program is taken away while a window is open: the window says so once the layer ends, and it is given up. */
static void a_program_taken_away_while_a_window_is_open_is_named(void) {
    host_world world;
    window only;
    install_session_world(&world, "taken-meanwhile");
    open_window(&world, &only, "one");
    double since = runtime_now_milliseconds();
    kill_pid(layer_pid(&world, PROVIDER_IDENTITY));
    take_program(&world, 0, PROGRAM_FORBIDDEN);
    CHECK(awaits_told(&only, GIVEN_UP, CRASHING_MILLISECONDS));
    double took = runtime_now_milliseconds() - since;
    printf("taken-meanwhile: given up after %.0f ms\n", took);
    CHECK(took >= PAUSES_MILLISECONDS);
    expect_unstartable_named(&only, PROVIDER);
    CHECK(is_reachable());
    give_program_back(&world, 0, PROGRAM_FORBIDDEN);
    close_window(&world, &only);
    end_world(&world);
}

/** Moves the front door's program away, as a system lets one move what runs, or back. */
static void move_front_program(const host_world *world, int away) {
    char rest[256];
    char *staged = runtime_joined(STAGED_BUNDLES_PATH, "c-host");
    char *version = staged_version(staged);
    snprintf(rest, sizeof rest, "bundles/c-host/%s/%s/" WEIVEL_HOST_FILE, version, runtime_platform_key());
    char *path = runtime_joined(world->base.cache, rest);
    spisor_memory_release(version);
    spisor_memory_release(staged);
    char *moved = runtime_joined(world->base.root, "moved-program");
    CHECK((away ? rename(path, moved) : rename(moved, path)) == 0);
    spisor_memory_release(moved);
    spisor_memory_release(path);
}

/**
 * The front door cannot be started again for a provider that got ready: the one in use goes on, no window says that the
 * provider is there, and it joins once it can, or stays out when it never can.
 */
static void a_provider_is_said_to_be_there_only_once_it_is(int comes_back) {
    host_world world;
    window only;
    long process = 0;
    session_shape shape = {"unjoined", 1, 0, 1};
    install_shape(&world, &shape, comes_back);
    world.ready_timeout = SHORT_WAIT;
    tell_plugin(&world, PROVIDER, "slow", "5000");
    open_reachable(&world, &only, "one");
    long front = layer_pid(&world, LOADER_ID);
    move_front_program(&world, 1);
    CHECK(awaits_told(&only, "tried again in", REPAIR_MILLISECONDS));
    CHECK(layer_pid(&world, LOADER_ID) == front);
    CHECK(is_reachable());
    if (comes_back) {
        expect_told(&only, "has " PROVIDER " now", 0, "it is not there yet");
        move_front_program(&world, 0);
        CHECK(awaits_told(&only, "has " PROVIDER " now", 2 * REPAIR_MILLISECONDS));
        CHECK(is_doubled("21 other\n", &process));
    } else {
        CHECK(awaits_told(&only, GIVEN_UP, 6 * REPAIR_MILLISECONDS));
        expect_told(&only, "has " PROVIDER " now", 0, "it never came");
        CHECK(is_reachable());
        move_front_program(&world, 0);
    }
    CHECK(starts_of(&world, PROVIDER) == 1);
    CHECK(ends_of_provider(&world) == 0);
    close_window(&world, &only);
    end_shape(&world, &shape);
    finish_world(&world);
}

/** A new front door goes on without a provider that does not answer it: nobody is told that it is there until it is. */
static void a_provider_the_new_front_door_did_not_reach_is_tried_again(void) {
#if CAN_DENY_THREADS
    if (is_denied_nothing()) {
        return;
    }
    host_world world;
    window only;
    long process = 0;
    session_shape shape = {"joined-deaf", 1, 0, 1};
    install_shape(&world, &shape, 0);
    world.ready_timeout = SHORT_WAIT;
    tell_plugin(&world, PROVIDER, "slow", "5000");
    tell_plugin(&world, PROVIDER, "starve", "1000");
    open_reachable(&world, &only, "one");
    long front = layer_pid(&world, LOADER_ID);
    expect_long_answer(asks("20000 own\n"), "a provider that got deaf before it joined");
    CHECK(awaits_told(&only, "tried again in", 2 * REPAIR_MILLISECONDS));
    CHECK(layer_pid(&world, LOADER_ID) != front);
    expect_told(&only, "has " PROVIDER " now", 0, "it is not there yet");
    CHECK(is_reachable());
    stop_telling(&world, PROVIDER, "starve");
    CHECK(awaits_told(&only, "has " PROVIDER " now", 3 * REPAIR_MILLISECONDS));
    CHECK(is_doubled("21 other\n", &process));
    CHECK(starts_of(&world, PROVIDER) == 1);
    CHECK(ends_of_provider(&world) == 0);
    close_window(&world, &only);
    end_shape(&world, &shape);
    finish_world(&world);
#else
    fputs("a_provider_the_new_front_door_did_not_reach: staged on Linux, which counts threads as processes\n", stderr);
#endif
}

/** The same for one that was never late, when the front door ended and the new one did not reach it. */
static void a_provider_a_front_door_started_again_did_not_reach_comes_back(void) {
#if CAN_DENY_THREADS
    if (is_denied_nothing()) {
        return;
    }
    host_world world;
    window only;
    long process = 0;
    session_shape shape = {"deaf-to-the-second", 1, 0, 1};
    install_shape(&world, &shape, 0);
    tell_plugin(&world, PROVIDER, "starve", "1500");
    open_reachable(&world, &only, "one");
    CHECK(is_doubled("21 other\n", &process));
    runtime_pause_milliseconds(2500);
    kill_pid(layer_pid(&world, LOADER_ID));
    CHECK(awaits_told(&only, "could not be reached; it is tried again in", 2 * REPAIR_MILLISECONDS));
    CHECK(is_reachable());
    stop_telling(&world, PROVIDER, "starve");
    CHECK(awaits_told(&only, "has " PROVIDER " now", 3 * REPAIR_MILLISECONDS));
    CHECK(is_doubled("21 other\n", &process));
    CHECK(starts_of(&world, PROVIDER) == 1);
    CHECK(ends_of_provider(&world) == 0);
    close_window(&world, &only);
    end_shape(&world, &shape);
    finish_world(&world);
#else
    fputs("a_provider_a_front_door_started_again_did_not_reach: staged on Linux, which counts threads as processes\n",
          stderr);
#endif
}

/** Nothing opens without the front door's own program, and the refusal says what to do. */
static void a_front_door_without_its_program_refuses_the_launch(void) {
    host_world world;
    window only;
    install_session_world(&world, "front-taken");
    char folder[256];
    snprintf(folder, sizeof folder, "bundles/c-host");
    char *bundles = runtime_joined(world.base.cache, folder);
    CHECK(runtime_remove_tree(bundles) == SPISOR_OK);
    spisor_memory_release(bundles);
    start_window(&world, &only, "refused");
    CHECK(program_finish(&only.launcher, START_TIMEOUT) == 1);
    expect_contains(only.launcher.err, "spisor-host-test" EXECUTABLE_ENDING " update", "what to do");
    program_free(&only.launcher);
    finish_world(&world);
}

/** What says who holds the provider cannot be written, as while a process that stands still has it open. */
static void a_provider_that_cannot_be_held_shuts_no_window(void) {
    host_world world;
    window windows[2];
    install_session_world(&world, "unheld");
    char *path = runtime_joined(world.base.state, "processes/" PROVIDER_IDENTITY ".json/in-the-way");
    CHECK(spisor_make_directories(path) == SPISOR_OK);
    for (int index = 0; index < 2; index++) {
        open_reachable(&world, &windows[index], index == 0 ? "first" : "beside");
        CHECK(windows[index].started_after < OPENING_MILLISECONDS);
        CHECK(awaits_told(&windows[index], "could not be used", REPAIR_MILLISECONDS));
    }
    char *folder = runtime_joined(world.base.state, "processes/" PROVIDER_IDENTITY ".json");
    CHECK(runtime_remove_tree(folder) == SPISOR_OK);
    spisor_memory_release(folder);
    spisor_memory_release(path);
    close_window(&world, &windows[1]);
    close_window(&world, &windows[0]);
    CHECK(gone_within(layer_pid(&world, LOADER_ID), END_MILLISECONDS));
    open_window(&world, &windows[0], "again");
    close_window(&world, &windows[0]);
    end_world(&world);
}

#if defined(_WIN32)

/** Another program has the record of who holds the provider open, so for some seconds nobody can write it. */
static void a_provider_that_serves_is_not_ended_as_a_window_cannot_hold_it(void) {
    host_world world;
    window windows[2];
    /* The provider cannot write that it runs either, which the hurried ones have to do more often. */
    session_hurry = NULL;
    install_session_world(&world, "kept-open");
    session_hurry = HURRY;
    open_window(&world, &windows[0], "one");
    long provider = layer_pid(&world, PROVIDER_IDENTITY);
    char *path = runtime_joined(world.base.state, "processes/" PROVIDER_IDENTITY ".json");
    HANDLE kept = CreateFileA(path, GENERIC_READ, FILE_SHARE_READ, NULL, OPEN_EXISTING, FILE_ATTRIBUTE_NORMAL, NULL);
    CHECK(kept != INVALID_HANDLE_VALUE);
    open_window(&world, &windows[1], "two");
    CHECK(is_met_running(provider));
    CloseHandle(kept);
    runtime_pause_milliseconds(4 * NOTED_MILLISECONDS);
    CHECK(is_reachable());
    CHECK(starts_of(&world, PROVIDER) == 1);
    CHECK(ends_of_provider(&world) == 0);
    close_window(&world, &windows[0]);
    runtime_pause_milliseconds(4 * NOTED_MILLISECONDS);
    cJSON *holders = holders_of(&world, PROVIDER_IDENTITY);
    CHECK(cJSON_GetArraySize(cJSON_GetObjectItemCaseSensitive(holders, "holders")) == 2);
    cJSON_Delete(holders);
    CHECK(is_met_running(provider));
    close_window(&world, &windows[1]);
    spisor_memory_release(path);
    end_world(&world);
}

#endif

static void no_program_that_cannot_start_keeps_a_window_shut(void) {
#if defined(_WIN32)
    a_provider_that_serves_is_not_ended_as_a_window_cannot_hold_it();
#endif
#if defined(_WIN32)
    /* As a console starts programs: Windows shows a dialog for one that is no valid image unless told not to. */
    SetErrorMode(0);
#endif
    a_provider_that_cannot_be_held_shuts_no_window();
    static const session_shape shapes[] = {{"taken", 1, 0, 0}, {"taken-optional", 1, 0, 1}, {"taken-healthy", 1, 1, 0}};
    for (size_t index = 0; index < sizeof shapes / sizeof *shapes; index++) {
        for (int how = 0; how < TAKEN_PROGRAMS; how++) {
            a_window_opens_though_a_program_cannot_be_started(&shapes[index], (taken_program)how);
        }
    }
    a_program_taken_away_while_a_window_is_open_is_named();
    a_front_door_without_its_program_refuses_the_launch();
}

/** Every shape with one kind of early end, which each turn begins with another of. */
static void every_shape_opens(int turn) {
    static const session_shape shapes[] = {{"two", 2, 0, 0},     {"three", 3, 0, 0},        {"one-healthy", 1, 1, 0},
                                           {"two-healthy", 2, 1, 0}, {"one-optional", 1, 0, 1}, {"two-optional", 2, 0, 1}};
    for (size_t index = 0; index < sizeof shapes / sizeof *shapes; index++) {
        a_window_opens_whatever_ends_beside_the_front_door(&shapes[index], turn);
    }
}

/**
 * Says how the times of a red case stood: one whose provider is back only after the long request was answered joins at
 * once, and no window is told of it.
 */
static void show_times(const host_world *world, double killed, double failed, double asked, double answered) {
    runtime_layer_look look;
    runtime_look_at_layer(world->base.state, PROVIDER_IDENTITY, &look);
    fprintf(stderr,
            "after the provider was ended: its request failed after %.0f ms, the provider was back after %.0f ms, and the "
            "long request, asked %.0f ms before, was answered after %.0f ms\n",
            failed - killed, runtime_number_or_nan(look.record, "publishedAt") - killed, killed - asked, answered - killed);
    runtime_end_look(&look);
}

/** Its consumer has another provider: calls to it fail at once, the others' go on, and it is back once they are done. */
static void a_layer_nobody_has_to_have_comes_back_in_a_pause(void) {
    host_world world;
    window windows[2];
    char text[64];
    long process = 0;
    int failures = check_failures;
    install_session_world_requiring(&world, "optional", EVERY_PLUGIN);
    open_reachable(&world, &windows[0], "one");
    CHECK(is_doubled("21 other\n", &process));
    long front = layer_pid(&world, LOADER_ID);
    long exporter = layer_pid(&world, PROVIDER_IDENTITY);
    double asked = runtime_now_milliseconds();
    socket_handle own = asks("8000 own\n");
    socket_handle other = asks("9000 other\n");
    runtime_pause_milliseconds(500);
    double since = runtime_now_milliseconds();
    kill_pid(exporter);
    CHECK(hears(other, text, sizeof text));
    double failed = runtime_now_milliseconds();
    CHECK(strncmp(text, "failed ", 7) == 0 && failed - since < FAILURE_MILLISECONDS);
    CHECK(is_doubled("21\n", &process) && process == front);
    CHECK(!is_doubled("21 other\n", &process));
    CHECK(awaits_told(&windows[0], "joins at the next pause", REPAIR_MILLISECONDS));
    expect_told(&windows[0], "goes on for now without " PROVIDER, 1, "the window names what ended");
    CHECK(layer_pid(&world, LOADER_ID) == front);
    CHECK(hears(own, text, sizeof text) && strncmp(text, "16000 ", 6) == 0);
    double answered = runtime_now_milliseconds();
    CHECK(awaits_told(&windows[0], "has " PROVIDER " now", REPAIR_MILLISECONDS));
    CHECK(is_doubled("21 other\n", &process));
    CHECK(starts_of(&world, PROVIDER) == 2);
    if (check_failures != failures) {
        show_times(&world, since, failed, asked, answered);
    }
    open_reachable(&world, &windows[1], "two");
    expect_told(&windows[1], PROVIDER, 0, "a window opened later misses nothing");
    close_window(&world, &windows[1]);
    long last_front = layer_pid(&world, LOADER_ID);
    long last_exporter = layer_pid(&world, PROVIDER_IDENTITY);
    close_window(&world, &windows[0]);
    expect_session_ended(&world, last_front, last_exporter);
    expect_no_socket_left(&world);
    open_reachable(&world, &windows[0], "again");
    CHECK(is_doubled("21 other\n", &process));
    close_window(&world, &windows[0]);
    end_world(&world);
}

/** Closes the window as close_window does; what its launcher wrote from start to end, freed. */
static char *close_and_read(host_world *world, window *opened) {
    release_application(world, opened->tag);
    CHECK(launcher_answer(opened) == 0);
    char *told = copy_text(opened->launcher.err == NULL ? "" : opened->launcher.err);
    program_free(&opened->launcher);
    return told;
}

/**
 * An application draws over what is written to its terminal while it runs, so the launcher says that again, and only
 * that, after it; a file has each line once.
 */
static void what_was_told_meanwhile_is_told_again_on_a_terminal(int terminal, const char *label) {
    host_world world;
    window windows[2];
    install_session_world_requiring(&world, label, EVERY_PLUGIN);
    world.terminal_attached = terminal;
    open_reachable(&world, &windows[0], "one");
    tell_plugin(&world, PROVIDER, "die", "0");
    kill_pid(layer_pid(&world, PROVIDER_IDENTITY));
    CHECK(awaits_told(&windows[0], GIVEN_UP, CRASHING_MILLISECONDS));
    expect_told(&windows[0], PROVIDER, 1, "the window names what ended");
    open_reachable(&world, &windows[1], "two");
    expect_told(&windows[1], PROVIDER, 1, "a window opened later is told before its application starts");
    char *second = close_and_read(&world, &windows[1]);
    char *first = close_and_read(&world, &windows[0]);
    CHECK(times_in(second, PROVIDER) == 1);
    size_t half = strlen(first) / 2;
    CHECK(terminal ? times_in(first, PROVIDER) == 2 && strncmp(first, first + half, half) == 0
                   : times_in(first, PROVIDER) == 1);
    spisor_memory_release(first);
    spisor_memory_release(second);
    end_world(&world);
}

static void a_layer_that_hangs_is_replaced_and_ended(const char *identity, const char *label) {
    host_world world;
    window only;
    long process = 0;
    install_session_world(&world, label);
    open_window(&world, &only, "one");
    long hanging = layer_pid(&world, identity);
    double since = runtime_now_milliseconds();
    hold_still(hanging, 1);
    CHECK(gone_within(hanging, HANGING_MILLISECONDS));
    while (!is_met_running(hanging) && !reaches_the_provider(&process) &&
           runtime_now_milliseconds() - since < HANGING_MILLISECONDS) {
        runtime_pause_milliseconds(50);
    }
    CHECK(reaches_the_provider(&process));
    printf("%s hung: the window was answered again after %.0f ms\n", identity, runtime_now_milliseconds() - since);
    stop_if_alive(hanging);
    close_window(&world, &only);
    expect_session_ended(&world, layer_pid(&world, LOADER_ID), layer_pid(&world, PROVIDER_IDENTITY));
    expect_no_socket_left(&world);
    finish_world(&world);
}

static void write_again(const char *path, const char *text) {
    CHECK(remove(path) == 0);
    write_file(path, text);
}

/**
 * Half written settings, as somebody saves them with a mistake, start no layer. That is no end of it: the window says
 * once which file it is, and the layer serves soon after the file is whole, which the window says too.
 */
static void a_layer_waits_until_the_settings_can_be_read(const char *label, const char *identity, int is_of_loader) {
    host_world world;
    window only;
    install_session_world(&world, label);
    open_reachable(&world, &only, "one");
    char *path = is_of_loader ? runtime_joined(world.base.user, LOADER_SETTINGS) : ecosystem_settings_path(&world);
    char *whole = read_text_file(path);
    write_again(path, "{ half");
    kill_pid(layer_pid(&world, identity));
    CHECK(awaits_told(&only, "settings.json cannot be read", REPAIR_MILLISECONDS));
    runtime_pause_milliseconds(HALF_WRITTEN_MILLISECONDS);
    expect_told(&only, "cannot be read", 1, "said once");
    expect_told(&only, "lost its plugins", 0, "not given up");
    expect_told(&only, GIVEN_UP, 0, "not given up beside the front door");
    expect_told(&only, "disabled", 0, "no plugin is blamed");
    write_again(path, whole);
    double since = runtime_now_milliseconds();
    if (repaired_after() < 0) {
        char *told = read_text_file(only.launcher.err_path);
        char *ready = text_in(world.base.state, "processes/" LOADER_ID ".ready.json");
        fprintf(stderr, "not back %.0f ms after the settings: told \"%s\", ready record %s\n",
                runtime_now_milliseconds() - since, told, ready == NULL ? "(none)" : ready);
        check_failures++;
        spisor_memory_release(ready);
        spisor_memory_release(told);
    }
    CHECK(awaits_told(&only, "the settings are read again", REPAIR_MILLISECONDS));
    spisor_memory_release(whole);
    spisor_memory_release(path);
    close_window(&world, &only);
    end_world(&world);
}

static void closing_the_application_ends_a_repair(void) {
    host_world world;
    window only;
    install_session_world(&world, "closing");
    open_window(&world, &only, "one");
    long front = layer_pid(&world, LOADER_ID);
    tell_plugin(&world, PROVIDER, "slow", "8000");
    kill_pid(layer_pid(&world, PROVIDER_IDENTITY));
    runtime_pause_milliseconds(3000);
    double since = runtime_now_milliseconds();
    close_window(&world, &only);
    double took = runtime_now_milliseconds() - since;
    printf("closed during a repair, the launch answered after %.0f ms\n", took);
    CHECK(took < CLOSE_MILLISECONDS);
    expect_session_ended(&world, front, layer_pid(&world, PROVIDER_IDENTITY));
    expect_session_ended(&world, layer_pid(&world, LOADER_ID), layer_pid(&world, PROVIDER_IDENTITY));
    finish_world(&world);
}

/** The front door was ended hard, so its record stays, and its id is this test's now. */
static void a_reused_id_is_no_importer(void) {
    host_world world;
    window only;
    install_session_world(&world, "reused");
    open_window(&world, &only, "one");
    long front = layer_pid(&world, LOADER_ID);
    long exporter = layer_pid(&world, PROVIDER_IDENTITY);
    kill_child(&only.launcher.child);
    release_child(&only.launcher.child);
    kill_pid(front);
    release_application(&world, "one");
    cJSON *record = json_in(world.base.state, "processes/" LOADER_ID ".ready.json");
    cJSON_SetNumberValue(cJSON_GetObjectItemCaseSensitive(record, "pid"), (double)current_process_id());
    char *text = cJSON_PrintUnformatted(record);
    write_in(world.base.state, "processes/" LOADER_ID ".ready.json", text);
    CHECK(gone_within(exporter, END_MILLISECONDS));
    stop_if_alive(exporter);
    cJSON_free(text);
    cJSON_Delete(record);
    finish_world(&world);
}

/** Every process of the session stood still for longer than a stamp is good for, then a window opens at once. */
static void a_window_opened_as_the_machine_wakes_keeps_the_session(void) {
    host_world world;
    window windows[2];
    install_session_world(&world, "sleeping");
    open_window(&world, &windows[0], "one");
    long front = layer_pid(&world, LOADER_ID);
    long exporter = layer_pid(&world, PROVIDER_IDENTITY);
    long launcher = windows[0].launcher.child.pid;
    meet_process(launcher);
    meet_process(launcher);
    hold_still(launcher, 1);
    hold_still(front, 1);
    hold_still(exporter, 1);
    runtime_pause_milliseconds(SLEEP_MILLISECONDS);
    start_window(&world, &windows[1], "two");
    hold_still(launcher, 0);
    runtime_pause_milliseconds(500);
    hold_still(exporter, 0);
    hold_still(front, 0);
    CHECK(has_application(&world, &windows[1], runtime_now_milliseconds()));
    runtime_pause_milliseconds(3000);
    CHECK(layer_pid(&world, LOADER_ID) == front);
    CHECK(layer_pid(&world, PROVIDER_IDENTITY) == exporter);
    CHECK(is_met_running(front) && is_met_running(exporter));
    close_window(&world, &windows[1]);
    close_window(&world, &windows[0]);
    end_world(&world);
}

static void publish_second_versions(host_world *world) {
    list_numbers_plugin(world, CONSUMER, "2.0.0", "c", "{\"consumes\": [\"session.numbers\"]}");
    list_numbers_plugin(world, PROVIDER, "2.0.0", SECOND_LANGUAGE, PROVIDES_NUMBERS);
    write_catalog(&world->base);
}

static int runs_second_versions(const host_world *world) {
    char *consumer = version_run(world, LOADER_ID, CONSUMER);
    char *provider = version_run(world, PROVIDER_IDENTITY, PROVIDER);
    long process = 0;
    int both = strcmp(consumer, "2.0.0") == 0 && strcmp(provider, "2.0.0") == 0 && reaches_the_provider(&process);
    spisor_memory_release(provider);
    spisor_memory_release(consumer);
    return both;
}

/** Plugins updated while windows are open: those go on at the version they run, and the next session runs the new. */
static void an_update_while_windows_are_open_comes_with_the_next_session(void) {
    host_world world;
    window windows[3];
    install_session_world(&world, "updating");
    open_window(&world, &windows[0], "one");
    long front = layer_pid(&world, LOADER_ID);
    long exporter = layer_pid(&world, PROVIDER_IDENTITY);
    publish_second_versions(&world);
    CHECK(world_install(&world, NULL, world.bin) == 0);
    open_window(&world, &windows[1], "two");
    CHECK(layer_pid(&world, LOADER_ID) == front && layer_pid(&world, PROVIDER_IDENTITY) == exporter);
    expect_version(&world, LOADER_ID, CONSUMER, "1.0.0");
    expect_version(&world, PROVIDER_IDENTITY, PROVIDER, "1.0.0");
    close_window(&world, &windows[1]);
    close_window(&world, &windows[0]);
    expect_session_ended(&world, front, exporter);
    open_window(&world, &windows[2], "three");
    CHECK(runs_second_versions(&world));
    close_window(&world, &windows[2]);
    end_world(&world);
}

/** Repaired after an update, the session runs one version of each plugin in both layers, never a mixture. */
static void a_session_repaired_after_an_update_is_whole(const char *identity, const char *label) {
    host_world world;
    window windows[2];
    install_session_world(&world, label);
    open_window(&world, &windows[0], "one");
    publish_second_versions(&world);
    CHECK(world_install(&world, NULL, world.bin) == 0);
    kill_pid(layer_pid(&world, identity));
    CHECK(repaired_after() >= 0);
    CHECK(awaits(runs_second_versions, &world, REPAIR_MILLISECONDS));
    open_window(&world, &windows[1], "two");
    close_window(&world, &windows[1]);
    close_window(&world, &windows[0]);
    end_world(&world);
}

/** A front door that ends for ever leaves its windows without plugins, said once, and is not started again and again. */
static void a_front_door_that_crashes_for_ever_is_given_up(void) {
    host_world world;
    window only;
    char text[64];
    install_session_world(&world, "crashing-front");
    open_window(&world, &only, "one");
    tell_plugin(&world, CONSUMER, "crash", "0");
    kill_pid(layer_pid(&world, LOADER_ID));
    CHECK(awaits_told(&only, "lost its plugins", CRASHING_MILLISECONDS));
    runtime_pause_milliseconds(QUIET_MILLISECONDS);
    size_t starts = starts_of(&world, CONSUMER);
    CHECK(starts <= MOST_STARTS);
    CHECK(!is_answered(text, sizeof text));
    expect_told(&only, "lost its plugins", 1, "the window is told");
    stop_telling(&world, CONSUMER, "crash");
    close_window(&world, &only);
    open_window(&world, &only, "again");
    close_window(&world, &only);
    end_world(&world);
}

/** Kills the front door and waits for another that answers in its place, said to be the times-th time. */
static void expect_front_door_back(const host_world *world, int times) {
    long ended = layer_pid(world, LOADER_ID);
    double since = runtime_now_milliseconds();
    kill_pid(ended);
    CHECK(gone_within(ended, STOP_ALLOWANCE));
    while (layer_pid(world, LOADER_ID) == ended && runtime_now_milliseconds() - since < REPAIR_MILLISECONDS) {
        runtime_pause_milliseconds(20);
    }
    CHECK(layer_pid(world, LOADER_ID) != ended && awaits(is_front_door_ready, world, REPAIR_MILLISECONDS));
    CHECK(is_reachable());
    printf("a front door alone was back %.0f ms after end %d\n", runtime_now_milliseconds() - since, times);
}

/** Whether three windows hold the front door, each by its launch and its application. */
static int is_held_by_all(const host_world *world) {
    cJSON *record = json_in(world->base.state, "processes/" LOADER_ID ".json");
    int holders = cJSON_GetArraySize(cJSON_GetObjectItemCaseSensitive(record, "holders"));
    cJSON_Delete(record);
    return holders == 2 * 3;
}

/** The machine was started anew since that repair was cut off, and with it the clock its time is on. */
static void a_repair_of_a_session_before_delays_none_of_this_one(void) {
    static const char cut_off[] = "{\"secret\": \"00112233445566778899aabbccddeeff00112233445566778899aabbccddeeff\", "
                                  "\"endpoints\": {}, \"repairs\": {\"c\": {\"due\": 1e15}}}";
    host_world world;
    window only;
    install_session_world_requiring(&world, "alone-before", ONLY_CONSUMER);
    write_in(world.base.state, "wire/" LOADER_ID ".json", cut_off);
    open_reachable(&world, &only, "one");
    expect_front_door_back(&world, 1);
    close_window(&world, &only);
    end_world(&world);
}

/** A session of a front door and no other layer, as one with no provider is, is watched as any other. */
static void a_front_door_alone_is_started_again(void) {
    host_world world;
    window windows[3];
    install_session_world_requiring(&world, "alone", ONLY_CONSUMER);
    open_reachable(&world, &windows[0], "one");
    open_reachable(&world, &windows[1], "two");
    for (int times = 1; times < MOST_STARTS; times++) {
        expect_front_door_back(&world, times);
    }
    CHECK(starts_of(&world, CONSUMER) == MOST_STARTS);
    kill_pid(layer_pid(&world, LOADER_ID));
    CHECK(awaits_told(&windows[0], "lost its plugins", REPAIR_MILLISECONDS));
    CHECK(awaits_told(&windows[1], "lost its plugins", REPAIR_MILLISECONDS));
    CHECK(!is_reachable());
    open_reachable(&world, &windows[2], "three");
    long front = layer_pid(&world, LOADER_ID);
    CHECK(awaits(is_held_by_all, &world, REPAIR_MILLISECONDS));
    close_window(&world, &windows[2]);
    runtime_pause_milliseconds(QUIET_MILLISECONDS);
    CHECK(is_reachable() && layer_pid(&world, LOADER_ID) == front);
    close_window(&world, &windows[1]);
    CHECK(is_reachable());
    close_window(&world, &windows[0]);
    CHECK(gone_within(front, END_MILLISECONDS));
    open_reachable(&world, &windows[0], "after");
    front = layer_pid(&world, LOADER_ID);
    close_window(&world, &windows[0]);
    CHECK(gone_within(front, END_MILLISECONDS));
    end_world(&world);
}

/** Whether a pause of the front door is under way, so its end was counted. */
static int is_pausing(const host_world *world) {
    cJSON *wire = json_in(world->base.state, "wire/" LOADER_ID ".json");
    const cJSON *front = cJSON_GetObjectItemCaseSensitive(cJSON_GetObjectItemCaseSensitive(wire, "repairs"), "c");
    int pauses = cJSON_GetObjectItemCaseSensitive(front, "due") != NULL;
    cJSON_Delete(wire);
    return pauses;
}

/**
 * A window opened once the front door ended starts it itself, before another window counted that end or in its pause;
 * that end and the one of the run it started count as any other.
 */
static void an_end_a_new_window_meets_counts(int is_counted, const char *label) {
    host_world world;
    window windows[2];
    install_session_world_requiring(&world, label, ONLY_CONSUMER);
    open_reachable(&world, &windows[0], "one");
    expect_front_door_back(&world, 1);
    long ended = layer_pid(&world, LOADER_ID);
    kill_pid(ended);
    CHECK(gone_within(ended, STOP_ALLOWANCE));
    CHECK(!is_counted || awaits(is_pausing, &world, REPAIR_MILLISECONDS));
    open_reachable(&world, &windows[1], "two");
    expect_front_door_back(&world, 3);
    kill_pid(layer_pid(&world, LOADER_ID));
    CHECK(awaits_told(&windows[0], "lost its plugins", REPAIR_MILLISECONDS));
    CHECK(awaits_told(&windows[1], "lost its plugins", REPAIR_MILLISECONDS));
    CHECK(!is_reachable() && starts_of(&world, CONSUMER) == MOST_STARTS);
    close_window(&world, &windows[1]);
    close_window(&world, &windows[0]);
    end_world(&world);
}

static void a_front_door_alone_that_crashes_for_ever_is_given_up(void) {
    host_world world;
    window only;
    install_session_world_requiring(&world, "alone-crashing", ONLY_CONSUMER);
    open_reachable(&world, &only, "one");
    tell_plugin(&world, CONSUMER, "crash", "0");
    kill_pid(layer_pid(&world, LOADER_ID));
    CHECK(awaits_told(&only, "lost its plugins", CRASHING_MILLISECONDS));
    runtime_pause_milliseconds(QUIET_MILLISECONDS);
    CHECK(starts_of(&world, CONSUMER) == MOST_STARTS);
    expect_told(&only, "lost its plugins", 1, "the window is told");
    stop_telling(&world, CONSUMER, "crash");
    close_window(&world, &only);
    open_reachable(&world, &only, "again");
    close_window(&world, &only);
    end_world(&world);
}

/** A front door that is being replaced hangs up on whom it took last: who asks it then goes on. */
static void asking_who_hung_up_ends_nobody(void) {
    struct sockaddr_in address = loopback(free_port());
    socket_handle listener = socket(AF_INET, SOCK_STREAM, 0);
    socket_handle client = socket(AF_INET, SOCK_STREAM, 0);
    CHECK(bind(listener, (struct sockaddr *)&address, sizeof address) == 0 && listen(listener, 1) == 0);
    CHECK(connect(client, (struct sockaddr *)&address, sizeof address) == 0);
    close_socket(accept(listener, NULL, NULL));
    int sent = 1;
    for (int turn = 0; sent && turn < 100; turn++) {
        sent = send_quietly(client, "21\n", 3);
        runtime_pause_milliseconds(10);
    }
    CHECK(!sent);
    close_socket(client);
    close_socket(listener);
}

/** What a session is told from another by, as each draws one of its own; freed. */
static char *secret_of_session(const host_world *world) {
    cJSON *wire = json_in(world->base.state, "wire/" LOADER_ID ".json");
    char *secret = copy_text(text_at(wire, "secret") == NULL ? "" : text_at(wire, "secret"));
    cJSON_Delete(wire);
    return secret;
}

/** Has the front door end until the launcher of the window that is open gives it up and holds no layer any more. */
static void give_front_door_up(const host_world *world, const window *opened) {
    tell_plugin(world, CONSUMER, "crash", "0");
    kill_pid(layer_pid(world, LOADER_ID));
    CHECK(awaits_told(opened, "lost its plugins", CRASHING_MILLISECONDS));
    stop_telling(world, CONSUMER, "crash");
    CHECK(gone_within(layer_pid(world, PROVIDER_IDENTITY), END_MILLISECONDS));
}

static void expect_session(const host_world *world, const char *secret, int is_same, const char *when) {
    char *now = secret_of_session(world);
    if ((strcmp(now, secret) == 0) != is_same) {
        fprintf(stderr, "%s: the session %s\n", when, is_same ? "was begun anew" : "went on");
        check_failures++;
    }
    spisor_memory_release(now);
}

/** Ends the application of a window whose launcher is gone, waiting until its process is. */
static void end_left_application(const host_world *world, const window *left) {
    cJSON *start = application_start(world, left->tag);
    const cJSON *pid = cJSON_GetObjectItemCaseSensitive(start, "pid");
    CHECK(cJSON_IsNumber(pid));
    if (cJSON_IsNumber(pid)) {
        meet_process((long)pid->valuedouble);
        CHECK(is_met_running((long)pid->valuedouble));
        release_application(world, left->tag);
        CHECK(gone_within((long)pid->valuedouble, STOP_ALLOWANCE));
    }
    cJSON_Delete(start);
}

/**
 * A window stays open though its launcher gave up, or was killed after that and only the application is left: the next
 * window joins its session, and one is begun anew once all are closed.
 */
static void a_window_whose_launcher_gave_up_is_still_open(int is_launcher_killed) {
    host_world world;
    window windows[2];
    install_session_world(&world, is_launcher_killed ? "gave-up-killed" : "gave-up");
    open_window(&world, &windows[0], "one");
    char *secret = secret_of_session(&world);
    give_front_door_up(&world, &windows[0]);
    if (is_launcher_killed) {
        kill_child(&windows[0].launcher.child);
        release_child(&windows[0].launcher.child);
    }
    open_reachable(&world, &windows[1], "two");
    expect_session(&world, secret, 1, "a window beside one that gave up");
    close_window(&world, &windows[1]);
    long front = layer_pid(&world, LOADER_ID);
    long provider = layer_pid(&world, PROVIDER_IDENTITY);
    if (is_launcher_killed) {
        expect_session_ended(&world, front, provider);
        end_left_application(&world, &windows[0]);
    } else {
        close_window(&world, &windows[0]);
        expect_session_ended(&world, front, provider);
    }
    open_window(&world, &windows[0], "after");
    expect_session(&world, secret, 0, "a window after all were closed");
    close_window(&world, &windows[0]);
    spisor_memory_release(secret);
    end_world(&world);
}

/** Something else stands where the open windows are noted, so one may be open: the window that finds it says so. */
static void windows_that_cannot_be_read_are_told_of(void) {
    static const char notes[] = "wire/" LOADER_ID ".windows";
    host_world world;
    window only;
    install_session_world(&world, "unread-windows");
    char *folder = runtime_joined(world.base.state, "wire");
    CHECK(spisor_make_directories(folder) == SPISOR_OK);
    write_in(world.base.state, notes, "no folder");
    open_window(&world, &only, "one");
    expect_told(&only, "which windows of " LOADER_ID " are open cannot be read", 1, "the window says so");
    expect_told(&only, "fix: close every window of " LOADER_ID, 1, "and what to do");
    close_window(&world, &only);
    expect_session_ended(&world, layer_pid(&world, LOADER_ID), layer_pid(&world, PROVIDER_IDENTITY));
    char *path = runtime_joined(world.base.state, notes);
    CHECK(remove(path) == 0);
    open_window(&world, &only, "two");
    expect_told(&only, "cannot be read", 0, "it is mended");
    close_window(&world, &only);
    spisor_memory_release(path);
    spisor_memory_release(folder);
    end_world(&world);
}

static void expect_planned(const host_world *world, const char *plugin, int is_planned, const char *when) {
    int out_of_memory = 0;
    cJSON *list = runtime_session_list(world->base.state, LOADER_ID, &out_of_memory);
    const cJSON *planned = cJSON_GetObjectItemCaseSensitive(list, "planned");
    if (list == NULL || (cJSON_GetObjectItemCaseSensitive(planned, plugin) != NULL) != is_planned) {
        fprintf(stderr, "%s: the session's list %s %s\n", when, list == NULL ? "is gone, not" : is_planned ? "lost" : "still has", plugin);
        check_failures++;
    }
    cJSON_Delete(list);
}

/**
 * What a session was to run stays in its list though the front door is given up and the plugin disabled: a window whose
 * prompts that plugin answered is still open, and nothing but the list tells the next one so.
 */
static void a_plugin_disabled_beside_a_window_that_gave_up_stays_in_the_list(void) {
    host_world world;
    window windows[2];
    const char *extra[] = {"--plugin", OWN_PROVIDER, NULL};
    install_session_world(&world, "gave-up-list");
    CHECK(world_install(&world, extra, world.bin) == 0);
    open_window(&world, &windows[0], "one");
    expect_planned(&world, OWN_PROVIDER, 1, "as the session begins");
    give_front_door_up(&world, &windows[0]);
    set_portable(&world.base, "plugins." OWN_PROVIDER ".enabled", cJSON_CreateFalse());
    open_reachable(&world, &windows[1], "two");
    expect_planned(&world, OWN_PROVIDER, 1, "beside a window that gave up");
    long front = layer_pid(&world, LOADER_ID);
    long provider = layer_pid(&world, PROVIDER_IDENTITY);
    close_window(&world, &windows[1]);
    close_window(&world, &windows[0]);
    expect_session_ended(&world, front, provider);
    open_window(&world, &windows[0], "after");
    expect_planned(&world, OWN_PROVIDER, 0, "once all were closed");
    close_window(&world, &windows[0]);
    end_world(&world);
}

/** A repair reads the layers again, so a plugin installed since, in a language this window knows no layer of, runs. */
static void a_repair_brings_in_a_layer_no_window_knew(void) {
    host_world world;
    window only;
    long process = 0;
    const char *extra[] = {"--plugin", THIRD_PROVIDER, NULL};
    install_session_world(&world, "enabled");
    list_numbers_plugin(&world, THIRD_PROVIDER, "1.0.0", THIRD_LANGUAGE, PROVIDES_NUMBERS);
    list_c_host_program_as(&world, THIRD_LANGUAGE);
    write_catalog(&world.base);
    open_window(&world, &only, "one");
    CHECK(world_install(&world, extra, world.bin) == 0);
    kill_pid(layer_pid(&world, LOADER_ID));
    CHECK(repaired_after() >= 0);
    long third = layer_pid(&world, LOADER_ID "." THIRD_LANGUAGE);
    CHECK(third != 0 && is_met_running(third));
    CHECK(reaches_the_provider(&process));
    close_window(&world, &only);
    CHECK(gone_within(third, END_MILLISECONDS));
    stop_if_alive(third);
    end_world(&world);
}

#define STAND_IN "stand-in"
#define STAND_IN_SECONDS 120
/** Well under the 10 seconds a layer is waited for. */
#define REUSED_OPEN_MILLISECONDS 8000

static const char *own_program;

/** A process of this test alone, which stands for the one the system gave a layer's id to. */
static child_process start_stand_in(void) {
    const char *arguments[] = {STAND_IN};
    child_process child = start_child(own_program, arguments, 1, 0, NULL);
    CHECK(child.pid > 0);
    return child;
}

static int stand_in(void) {
    for (int second = 0; second < STAND_IN_SECONDS; second++) {
        runtime_pause_milliseconds(1000);
    }
    return 0;
}

/** Has the holders of identity's layer name pid as running, as they do for a moment after that layer ended. */
static void give_id_on(const host_world *world, const char *identity, long pid) {
    char name[256];
    char text[256];
    char *folder = runtime_joined(world->base.state, "processes");
    CHECK(spisor_make_directories(folder) == SPISOR_OK);
    snprintf(name, sizeof name, "processes/%s.json", identity);
    snprintf(text, sizeof text, "{\"pid\":%ld,\"aliveAwake\":%.0f,\"checkMilliseconds\":5000,\"holders\":[],\"holderStarts\":[]}\n", pid,
             floor(runtime_clock_milliseconds()));
    write_in(world->base.state, name, text);
    spisor_memory_release(folder);
}

/** The id a layer left behind belongs to another program by now, which only the start in the record tells. */
static int a_process_with_a_left_layer_s_id_outlives_the_last_window(void) {
    host_world world;
    window only;
    long provider = 0;
    install_session_world(&world, "left-id-given-on");
    open_window(&world, &only, "one");
    child_process other = start_stand_in();
    double started = runtime_process_start((double)other.pid);
    int hangs = hang_unheld_provider(&world, &only, &provider, NAMED_BY_NOBODY);
    if (hangs) {
        give_ready_id_on(&world, other.pid);
    }
    close_window(&world, &only);
    runtime_pause_milliseconds(500);
    CHECK(runtime_is_process((double)other.pid, started));
    kill_child(&other);
    release_child(&other);
    stop_if_alive(provider);
    end_world(&world);
    return hangs;
}

/** @implNote Tried again where the provider had left before it was stopped, as its record went with it. */
static void a_process_that_got_a_left_layer_s_id_is_not_ended_with_the_last_window(void) {
    int hung = 0;
    for (int time = 0; !hung && time < LEAVING_TRIES; time++) {
        hung = a_process_with_a_left_layer_s_id_outlives_the_last_window();
    }
    CHECK(hung);
}

/** A launch that meets a layer's id with a process that is none of spisor's. */
typedef struct reused_id {
    const char *label;
    const char *plugins;
    const char *identity;
    int is_interrupted;
} reused_id;

/** Whether the application starts in that time; once it runs, Ctrl+C is its own, as Windows gives it the whole console. */
static int opens_within(const host_world *world, const window *opened, double milliseconds) {
    double since = runtime_now_milliseconds();
    cJSON *start = NULL;
    while ((start = application_start(world, opened->tag)) == NULL && runtime_now_milliseconds() - since < milliseconds) {
        runtime_pause_milliseconds(20);
    }
    int opens = start != NULL;
    cJSON_Delete(start);
    return opens;
}

static void a_launch_never_ends_a_process_that_got_a_layer_s_id(const reused_id *reused) {
    host_world world;
    window only;
    install_session_world_requiring(&world, reused->label, reused->plugins);
    child_process other = start_stand_in();
    double started = runtime_process_start((double)other.pid);
    give_id_on(&world, reused->identity, other.pid);
    double since = runtime_now_milliseconds();
    start_window(&world, &only, "only");
    int is_open = reused->is_interrupted && opens_within(&world, &only, INTERRUPTED_AFTER_MILLISECONDS);
    if (reused->is_interrupted && !is_open) {
        interrupt_launcher(&only);
    }
    int opened = is_open || has_application(&world, &only, since);
    runtime_pause_milliseconds(500);
    if (!runtime_is_process((double)other.pid, started)) {
        fprintf(stderr, "%s: the process that got the layer's id was ended\n", reused->label);
        check_failures++;
    }
    if (opened) {
        close_window(&world, &only);
    } else {
        CHECK(launcher_answer(&only) == (reused->is_interrupted ? INTERRUPTED_CODE : 1));
        program_free(&only.launcher);
    }
    kill_child(&other);
    release_child(&other);
    end_world(&world);
}

/** The holders say when the layer started, so it is seen at once that another process has its id, and nobody waits. */
static void a_launch_waits_for_no_process_that_got_a_layer_s_id(const char *plugins, const char *identity,
                                                                const char *label) {
    host_world world;
    window only;
    char name[256];
    install_session_world_requiring(&world, label, plugins);
    child_process other = start_stand_in();
    double started = runtime_process_start((double)other.pid);
    give_id_on(&world, identity, other.pid);
    snprintf(name, sizeof name, "processes/%s.json", identity);
    cJSON *holders = json_in(world.base.state, name);
    cJSON_AddNumberToObject(holders, "started", started - 1);
    char *text = cJSON_PrintUnformatted(holders);
    write_in(world.base.state, name, text);
    double since = runtime_now_milliseconds();
    start_window(&world, &only, "only");
    CHECK(has_application(&world, &only, since));
    CHECK(only.started_after < REUSED_OPEN_MILLISECONDS);
    CHECK(runtime_is_process((double)other.pid, started));
    close_window(&world, &only);
    kill_child(&other);
    release_child(&other);
    cJSON_free(text);
    cJSON_Delete(holders);
    end_world(&world);
}

static void no_launch_ends_a_process_that_got_a_layer_s_id(void) {
    static const char *const both = "[\"" CONSUMER "\", \"" PROVIDER "\"]";
    const reused_id reused[] = {{"stranger-waited", WITH_OWN, LOADER_ID, 0},
                                {"stranger-interrupted", WITH_OWN, LOADER_ID, 1},
                                {"stranger-front", both, LOADER_ID, 0},
                                {"stranger-front-interrupted", both, LOADER_ID, 1},
                                {"stranger-beside", both, PROVIDER_IDENTITY, 0},
                                {"stranger-beside-interrupted", both, PROVIDER_IDENTITY, 1}};
    let_programs_be_interrupted();
    for (size_t index = 0; index < sizeof reused / sizeof *reused; index++) {
        a_launch_never_ends_a_process_that_got_a_layer_s_id(&reused[index]);
    }
    a_launch_waits_for_no_process_that_got_a_layer_s_id(WITH_OWN, LOADER_ID, "stranger-known");
    a_launch_waits_for_no_process_that_got_a_layer_s_id(both, PROVIDER_IDENTITY, "stranger-known-beside");
}

static int is_asked(const char *only, const char *name) {
    return only == NULL || strcmp(only, name) == 0;
}

/** Whether only names part, a run of its own, or name, one case of it. */
static int is_in_part(const char *only, const char *part, const char *name) {
    return only != NULL && (strcmp(only, part) == 0 || strcmp(only, name) == 0);
}

/** Each case that is in no run of its own (CMakeLists.txt), or with a word that run or case alone. */
int main(int count, char **arguments) {
    const char *only = count > 1 ? arguments[1] : NULL;
    own_program = arguments[0];
    if (only != NULL && strcmp(only, STAND_IN) == 0) {
        return stand_in();
    }
    user_path_guard guard;
#if defined(_WIN32)
    WSADATA data;
    WSAStartup(MAKEWORD(2, 2), &data);
#endif
    guard_user_path(&guard);
    session_hurry = HURRY;
    if (is_asked(only, "hung-up")) {
        asking_who_hung_up_ends_nobody();
    }
    if (is_asked(only, "installed")) {
        a_layer_installed_while_a_window_is_open_waits_until_all_are_closed();
        a_new_front_door_brings_in_what_was_installed_while_windows_are_open();
        a_window_brings_in_a_layer_only_a_closed_one_knew();
        a_repair_brings_in_a_layer_no_window_knew();
    }
    if (is_asked(only, "alone")) {
        a_repair_of_a_session_before_delays_none_of_this_one();
        a_front_door_alone_is_started_again();
        an_end_a_new_window_meets_counts(0, "alone-uncounted");
        an_end_a_new_window_meets_counts(1, "alone-paused");
        a_front_door_alone_that_crashes_for_ever_is_given_up();
    }
    if (is_asked(only, "reopening")) {
        a_layer_installed_comes_in_though_the_session_still_runs();
        a_mended_layer_comes_in_though_the_session_still_runs();
    }
    if (is_in_part(only, "endings", "crashing")) {
        a_layer_that_crashes_for_ever_is_given_up("1500", "crashing");
        a_layer_that_crashes_for_ever_is_given_up("0", "crashing-at-once");
        a_front_door_that_crashes_for_ever_is_given_up();
    }
    if (is_in_part(only, "endings", "gave-up")) {
        a_window_whose_launcher_gave_up_is_still_open(0);
        a_window_whose_launcher_gave_up_is_still_open(1);
        windows_that_cannot_be_read_are_told_of();
        a_plugin_disabled_beside_a_window_that_gave_up_stays_in_the_list();
    }
    if (is_in_part(only, "endings", "early")) {
        a_window_opens_though_a_provider_ends_early("die", "0", "ends-before-ready");
        a_window_opens_though_a_provider_ends_early("crash", "0", "ends-at-ready");
        a_window_opens_though_a_provider_ends_early("crash", "300", "ends-after-ready");
    }
    for (int turn = 0; turn < EARLY_ENDS; turn++) {
        char part[32];
        snprintf(part, sizeof part, "shapes_%d", turn);
        if (only != NULL && strcmp(only, part) == 0) {
            every_shape_opens(turn);
        }
    }
    if (only != NULL && strcmp(only, "stuck") == 0) {
        no_hanging_provider_keeps_a_window_shut();
    }
    if (only != NULL && strcmp(only, "hung") == 0) {
        a_later_launch_ends_a_front_door_that_hung_alone("hung-alone", 0);
        a_later_launch_ends_a_front_door_that_hung_alone("hung-alone-long", 16000);
        a_window_opened_while_the_front_door_starts_for_long_shares_it();
        a_hanging_provider_is_ended_though_the_clock_was_set_back();
        a_provider_that_hangs_once_ready_goes_with_the_last_window();
        a_provider_that_takes_long_to_leave_saves_its_state();
        a_window_opened_while_a_provider_leaves_lets_it_save_its_state();
        a_launch_interrupted_while_a_layer_leaves_lets_it_save_its_state("interrupted-while-leaving", PROVIDER,
                                                                         PROVIDER_IDENTITY);
        a_launch_interrupted_while_a_layer_leaves_lets_it_save_its_state("interrupted-front-leaving", CONSUMER, LOADER_ID);
        an_ordinary_close_waits_for_nobody();
    }
    if (is_in_part(only, "hung", "checking")) {
        a_front_door_that_checks_for_updates_ends_at_once();
        a_front_door_that_checks_for_updates_goes_on_serving();
    }
    if (is_in_part(only, "hung", "checking-late")) {
        a_front_door_that_waits_for_a_server_ends_without_it();
    }
    if (only != NULL && strcmp(only, "unwatched") == 0) {
        a_provider_nobody_waits_for_ends_itself_when_it_hangs("unwatched-leaves", LEAVES_LAST, 1);
        a_provider_nobody_waits_for_ends_itself_when_it_hangs("unwatched-hangs", HANGING_FOR, 0);
    }
    if (only != NULL && strcmp(only, "leaving") == 0) {
        a_provider_that_leaves_an_open_window_saves_its_state();
        a_provider_that_leaves_before_it_joined_saves_its_state();
        a_front_door_that_leaves_an_open_window_saves_its_state();
        a_closing_window_says_what_it_waits_for_and_is_let_go();
        two_layers_that_hang_while_they_leave_go_together();
        a_launch_that_waits_for_another_says_so_and_is_let_go();
    }
    if (only != NULL && strcmp(only, "unreached") == 0) {
        /* A provider that stands still is to be deaf and not silent for as long as a launch asks it. */
        session_hurry = NULL;
        no_provider_the_front_door_cannot_reach_shuts_a_window();
    }
#if defined(_WIN32)
    if (only != NULL && strcmp(only, "kept") == 0) {
        a_provider_that_serves_is_not_ended_as_a_window_cannot_hold_it();
    }
#endif
    if (only != NULL && strcmp(only, "unjoined") == 0) {
        a_provider_is_said_to_be_there_only_once_it_is(1);
        a_provider_is_said_to_be_there_only_once_it_is(0);
        a_provider_the_new_front_door_did_not_reach_is_tried_again();
        a_provider_a_front_door_started_again_did_not_reach_comes_back();
    }
    if (only != NULL && strcmp(only, "no-pause") == 0) {
        a_provider_does_not_wait_for_ever_for_a_pause();
    }
    if (only != NULL && strcmp(only, "answers") == 0) {
        nothing_that_joins_cuts_a_running_answer();
    }
    if (only != NULL && strcmp(only, "last_moment") == 0) {
        a_provider_ready_at_the_last_moment_shuts_no_window();
    }
    if (only != NULL && strcmp(only, "last_answer") == 0) {
        a_provider_ready_late_and_silent_shuts_no_window("silent-too-late", SHORT_WAIT, "3600",
                                                         "was not ready within 3 seconds");
        a_provider_ready_late_and_silent_shuts_no_window("silent-in-time", SHORT_WAIT, "2000", "goes on for now without");
        a_provider_ready_late_and_silent_shuts_no_window("silent-for-long", NULL, "9000", "goes on for now without");
        a_provider_that_answers_never_pays_for_a_late_one();
        a_front_door_slow_by_itself_costs_no_provider();
        a_front_door_slow_beside_two_providers_opens();
        a_front_door_that_hangs_as_it_is_repaired_is_ended();
        a_front_door_that_hangs_is_named_as_what_failed();
        a_second_window_opens_when_the_front_door_it_waits_for_is_ended();
    }
    if (only != NULL && strcmp(only, "late") == 0) {
        a_late_provider_comes_in_once_it_is_ready();
    }
    if (only != NULL && strcmp(only, "unstartable") == 0) {
        no_program_that_cannot_start_keeps_a_window_shut();
    }
    if (is_in_part(only, "endings", "counting")) {
        ends_are_counted_though_no_layer_lives();
        ends_are_counted_while_the_front_door_starts();
        a_new_session_tries_a_given_up_layer_once();
    }
    if (is_asked(only, "paused")) {
        a_window_opened_while_a_layer_is_paused_is_told();
    }
    if (is_asked(only, "optional")) {
        a_layer_nobody_has_to_have_comes_back_in_a_pause();
        what_was_told_meanwhile_is_told_again_on_a_terminal(1, "told-again");
        what_was_told_meanwhile_is_told_again_on_a_terminal(0, "told-once");
    }
    if (is_asked(only, "hanging")) {
        a_layer_that_hangs_is_replaced_and_ended(PROVIDER_IDENTITY, "hanging-exporter");
        a_layer_that_hangs_is_replaced_and_ended(LOADER_ID, "hanging-front");
    }
    if (is_asked(only, "unread-settings")) {
        a_layer_waits_until_the_settings_can_be_read("unread-settings", LOADER_ID, 1);
        a_layer_waits_until_the_settings_can_be_read("unread-sources", LOADER_ID, 0);
        a_layer_waits_until_the_settings_can_be_read("unread-beside", PROVIDER_IDENTITY, 1);
        a_layer_waits_until_the_settings_can_be_read("unread-sources-beside", PROVIDER_IDENTITY, 0);
    }
    if (is_asked(only, "closing")) {
        closing_the_application_ends_a_repair();
    }
    if (only != NULL && strcmp(only, "stranger") == 0) {
        a_process_that_got_a_left_layer_s_id_is_not_ended_with_the_last_window();
        no_launch_ends_a_process_that_got_a_layer_s_id();
    }
    if (is_asked(only, "reused")) {
        a_reused_id_is_no_importer();
    }
    if (is_asked(only, "sleeping")) {
        a_window_opened_as_the_machine_wakes_keeps_the_session();
    }
    if (is_asked(only, "updating")) {
        an_update_while_windows_are_open_comes_with_the_next_session();
        a_session_repaired_after_an_update_is_whole(PROVIDER_IDENTITY, "updated-exporter");
        a_session_repaired_after_an_update_is_whole(LOADER_ID, "updated-front");
    }
    expect_user_path_unchanged(&guard);
    return check_summary("session_repair_test");
}
