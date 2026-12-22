/**
 * @file
 * The life of a session of two layers whose front door calls a provider in the other, through spisor-host launch: closed
 * and reopened, each layer killed, two launches at once, and layers whose contracts differ. The front door listens at a
 * fixed port, as forebay's proxy does, and an application reaches the provider only through it, so each window is judged
 * by what its application would be answered.
 */

#if defined(_WIN32)
#include <winsock2.h>
#else
/** Apple's headers hide INADDR_LOOPBACK under the _POSIX_C_SOURCE the install fixture asks for otherwise. */
#define _DARWIN_C_SOURCE
#endif

#include "c_plugin_fixture.h"

#if defined(_WIN32)
typedef SOCKET socket_handle;
#define NO_SOCKET INVALID_SOCKET
#define close_socket closesocket
#else
#include <arpa/inet.h>
#include <netinet/in.h>
#include <sys/socket.h>
typedef int socket_handle;
#define NO_SOCKET (-1)
#define close_socket close
#endif

#define CONSUMER "numbers-consumer"
#define PROVIDER "numbers-provider"
#define SECOND_LANGUAGE "fixture-two"
#define PROVIDER_IDENTITY LOADER_ID "." SECOND_LANGUAGE
/** The one library id, beside runtime, an install names in a language host's boot hint. */
#define HINTED_LIBRARY "forebay-library"
/** How long a window whose layer died may take to be answered again, and a session to end once unheld. */
#define REPAIR_MILLISECONDS 15000
#define END_MILLISECONDS (3 * 5000 + STOP_ALLOWANCE)

/** One launch of the loader and the tag of its application. */
typedef struct window {
    program launcher;
    char tag[32];
    double started_after;
    int answered;
} window;

static unsigned short front_door_port;

static struct sockaddr_in loopback(unsigned short port) {
    struct sockaddr_in address;
    memset(&address, 0, sizeof address);
    address.sin_family = AF_INET;
    address.sin_port = htons(port);
    address.sin_addr.s_addr = htonl(INADDR_LOOPBACK);
    return address;
}

/** A port nothing listens at now, which the world's front door takes. */
static unsigned short free_port(void) {
    struct sockaddr_in address = loopback(0);
    socket_handle probe = socket(AF_INET, SOCK_STREAM, 0);
#if defined(_WIN32)
    int length = sizeof address;
#else
    socklen_t length = sizeof address;
#endif
    CHECK(bind(probe, (struct sockaddr *)&address, sizeof address) == 0);
    CHECK(getsockname(probe, (struct sockaddr *)&address, &length) == 0);
    close_socket(probe);
    return ntohs(address.sin_port);
}

/** Asks the front door to double 21, as an application would: 1 with its answer in text, 0 when it is not reached. */
static int is_answered(char *text, size_t capacity) {
    struct sockaddr_in address = loopback(front_door_port);
    socket_handle client = socket(AF_INET, SOCK_STREAM, 0);
    int received = 0;
    memset(text, 0, capacity);
    if (connect(client, (struct sockaddr *)&address, sizeof address) == 0 && send(client, "21\n", 3, 0) == 3) {
        received = (int)recv(client, text, (int)capacity - 1, 0);
    }
    close_socket(client);
    return received > 0;
}

static int reaches_the_provider(long *process) {
    char text[64];
    unsigned doubled = 0;
    unsigned answered_by = 0;
    int reached = is_answered(text, sizeof text) && sscanf(text, "%u %u", &doubled, &answered_by) == 2 && doubled == 42;
    *process = reached ? (long)answered_by : 0;
    return reached;
}

static long layer_pid(const host_world *world, const char *identity) {
    cJSON *holders = holders_of(world, identity);
    const cJSON *pid = cJSON_GetObjectItemCaseSensitive(holders, "pid");
    long found = cJSON_IsNumber(pid) ? (long)pid->valuedouble : 0;
    cJSON_Delete(holders);
    meet_process(found);
    return found;
}

/** The numbers plugin as id in language, its manifest's capabilities the JSON object given. */
static void list_numbers_plugin(host_world *world, const char *id, const char *language, const char *capabilities) {
    char manifest[1024];
    char rest[128];
    snprintf(manifest, sizeof manifest,
             "{\"id\": \"%s\", \"importName\": \"%s\", \"api\": 1, \"version\": \"1.0.0\", \"language\": \"%s\", "
             "\"entry\": \"%s\", \"capabilities\": %s}",
             id, id, language, file_name_of(NUMBERS_PLUGIN_PATH), capabilities);
    snprintf(rest, sizeof rest, "inputs/%s", id);
    char *folder = runtime_joined(world->base.root, rest);
    char *path = runtime_joined(folder, "plugin.json");
    write_in(folder, "plugin.json", manifest);
    list_built_plugin(world, path, NUMBERS_PLUGIN_PATH);
    spisor_memory_release(path);
    spisor_memory_release(folder);
}

static void list_numbers_library(install_base *base) {
    cJSON *item = catalog_item(base, HINTED_LIBRARY, "library", NULL, "1.0.0");
    list_platform_copy(base, item, HINTED_LIBRARY, "1.0.0", "library.json", NUMBERS_DECLARATION_PATH);
    list_platform_copy(base, item, HINTED_LIBRARY, "1.0.0", file_name_of(NUMBERS_LIBRARY_PATH), NUMBERS_LIBRARY_PATH);
}

static void install_session_world(host_world *world, const char *label) {
    char port[32];
    start_world_at(world, "life", label);
    install_fake_application(world);
    install_base *base = &world->base;
    list_native_spisor_host(base, "1.0.0");
    char *runtime_folder = runtime_joined(STAGED_BUNDLES_PATH, "runtime");
    list_runtime_staged_in(base, runtime_folder);
    spisor_memory_release(runtime_folder);
    list_numbers_library(base);
    list_loader_requiring(base, LOADER_ID, "1.0.0",
                          application_json(APPLICATION_ID, APPLICATION_ID, "{\"fake\": \"fixture-pkg\"}"), "[]", 0, "[]",
                          "[\"" CONSUMER "\", \"" PROVIDER "\"]");
    list_numbers_plugin(world, CONSUMER, "c", "{\"consumes\": [\"session.numbers\"]}");
    list_numbers_plugin(world, PROVIDER, SECOND_LANGUAGE, "{\"provides\": [\"session.numbers\"]}");
    list_staged_c_host(base);
    list_c_host_program_as(world, SECOND_LANGUAGE);
    write_catalog(base);
    front_door_port = free_port();
    snprintf(port, sizeof port, "%u", (unsigned)front_door_port);
    write_in(base->root, "activations.txt.port", port);
    CHECK(world_install(world, NULL, world->bin) == 0);
}

static void start_window(host_world *world, window *opened, const char *tag) {
    const char *passed[] = {opened->tag, "0", NULL};
    memset(opened, 0, sizeof *opened);
    snprintf(opened->tag, sizeof opened->tag, "%s", tag);
    launch(world, &opened->launcher, passed, NULL);
}

/** Waits until the window's application started or its launcher answered; 1 for the first. */
static int has_application(const host_world *world, window *opened, double since) {
    cJSON *start = NULL;
    while ((start = application_start(world, opened->tag)) == NULL && !opened->answered &&
           runtime_now_milliseconds() - since < 2 * START_TIMEOUT) {
        opened->answered = program_wait(&opened->launcher, 10);
    }
    opened->started_after = runtime_now_milliseconds() - since;
    int started = start != NULL;
    cJSON_Delete(start);
    return started;
}

/** What the launcher answered, with what it wrote read, whether or not has_application saw it answer already. */
static int launcher_answer(window *opened) {
    if (!opened->answered) {
        return program_finish(&opened->launcher, START_TIMEOUT);
    }
    release_child(&opened->launcher.child);
    opened->launcher.out = read_text_file(opened->launcher.out_path);
    opened->launcher.err = read_text_file(opened->launcher.err_path);
    return opened->launcher.exit_code;
}

/** Closes the window as its user does; 1 when its launcher answered 0. */
static int close_window(const host_world *world, window *opened) {
    release_application(world, opened->tag);
    int answered = launcher_answer(opened) == 0;
    if (!answered) {
        fprintf(stderr, "%s: the launch answered %d: %s\n", opened->tag, opened->launcher.exit_code,
                opened->launcher.err == NULL ? "" : opened->launcher.err);
        check_failures++;
    }
    program_free(&opened->launcher);
    return answered;
}

/** Opens a window whose application reaches the provider; 0 with a failed check when it does not. */
static int open_window(host_world *world, window *opened, const char *tag) {
    double since = runtime_now_milliseconds();
    char text[64] = "";
    long process = 0;
    start_window(world, opened, tag);
    int started = has_application(world, opened, since);
    int reached = started && reaches_the_provider(&process);
    if (!reached) {
        if (started) {
            is_answered(text, sizeof text);
        }
        fprintf(stderr, "%s: the application %s after %.0f ms, and the front door answers \"%s\"\n", tag,
                started ? "started" : "did not start", opened->started_after, text);
        check_failures++;
    }
    return started;
}

static void expect_session_ended(const host_world *world, long front, long exporter) {
    CHECK(gone_within(front, END_MILLISECONDS));
    CHECK(gone_within(exporter, END_MILLISECONDS));
    stop_if_alive(front);
    stop_if_alive(exporter);
    (void)world;
}

static void end_world(host_world *world) {
    expect_session_ended(world, layer_pid(world, LOADER_ID), layer_pid(world, PROVIDER_IDENTITY));
    finish_world(world);
}

/** How a closed window is waited on before the next opens: not at all, or until one of its layers left first. */
typedef enum reopening { AT_ONCE, FRONT_DOOR_LEFT, EXPORTER_LEFT, BOTH_LEFT, REOPENINGS } reopening;

static const char *const REOPENING_NAMES[REOPENINGS] = {"at once", "the front door left first", "the exporter left first",
                                                        "both left"};

/** @implNote An exporter outlives its importer in every ordinary close, so one leaving first is ended here. */
static void wait_for_reopening(reopening how, long front, long exporter) {
    if (how == EXPORTER_LEFT) {
        kill_pid(exporter);
        CHECK(gone_within(exporter, STOP_ALLOWANCE));
    } else if (how != AT_ONCE) {
        CHECK(gone_within(front, END_MILLISECONDS));
    }
    if (how == BOTH_LEFT) {
        CHECK(gone_within(exporter, END_MILLISECONDS));
    }
}

static void a_closed_application_reopens_whichever_layer_left(int times) {
    host_world world;
    window each;
    char tag[32];
    double longest[REOPENINGS] = {0};
    double total[REOPENINGS] = {0};
    int count[REOPENINGS] = {0};
    install_session_world(&world, "reopen");
    open_window(&world, &each, "first");
    printf("the first launch started its application after %.0f ms\n", each.started_after);
    for (int index = 0; index < times; index++) {
        reopening how = (reopening)(index % REOPENINGS);
        long front = layer_pid(&world, LOADER_ID);
        long exporter = layer_pid(&world, PROVIDER_IDENTITY);
        close_window(&world, &each);
        wait_for_reopening(how, front, exporter);
        snprintf(tag, sizeof tag, "again-%d", index);
        open_window(&world, &each, tag);
        longest[how] = each.started_after > longest[how] ? each.started_after : longest[how];
        total[how] += each.started_after;
        count[how]++;
    }
    for (int how = 0; how < REOPENINGS; how++) {
        printf("reopened %d times, %s: mean %.0f ms, longest %.0f ms\n", count[how], REOPENING_NAMES[how],
               count[how] == 0 ? 0 : total[how] / count[how], longest[how]);
    }
    fflush(stdout);
    close_window(&world, &each);
    end_world(&world);
}

/** Waits until the front door answers from a provider again, answering how long it took, or -1. */
static double repaired_after(void) {
    double since = runtime_now_milliseconds();
    long process = 0;
    while (runtime_now_milliseconds() - since < REPAIR_MILLISECONDS) {
        if (reaches_the_provider(&process)) {
            return runtime_now_milliseconds() - since;
        }
        runtime_pause_milliseconds(20);
    }
    return -1;
}

/** Two windows open, the layer of identity killed: a third opened at once is whole, and the first two go on. */
static void a_window_opened_right_after_a_layer_was_killed_is_whole(const char *identity, const char *label) {
    host_world world;
    window windows[3];
    install_session_world(&world, label);
    open_window(&world, &windows[0], "one");
    open_window(&world, &windows[1], "two");
    long killed = layer_pid(&world, identity);
    kill_pid(killed);
    CHECK(gone_within(killed, STOP_ALLOWANCE));
    open_window(&world, &windows[2], "three");
    printf("%s killed: the next window started after %.0f ms\n", identity, windows[2].started_after);
    close_window(&world, &windows[2]);
    CHECK(repaired_after() >= 0);
    close_window(&world, &windows[1]);
    CHECK(repaired_after() >= 0);
    close_window(&world, &windows[0]);
    end_world(&world);
}

static void an_open_window_goes_on_after_a_layer_was_killed(const char *identity, const char *label) {
    host_world world;
    window only;
    install_session_world(&world, label);
    open_window(&world, &only, "one");
    long killed = layer_pid(&world, identity);
    kill_pid(killed);
    CHECK(gone_within(killed, STOP_ALLOWANCE));
    double after = repaired_after();
    printf("%s killed: the open window was answered again after %.0f ms\n", identity, after);
    CHECK(after >= 0);
    close_window(&world, &only);
    end_world(&world);
}

/** With no launcher left to start the exporter again, the application is refused its connection, never told nothing. */
static void a_window_whose_launcher_died_fails_once_its_exporter_did(void) {
    host_world world;
    window only;
    char text[64];
    install_session_world(&world, "silent");
    open_window(&world, &only, "one");
    kill_child(&only.launcher.child);
    release_child(&only.launcher.child);
    long exporter = layer_pid(&world, PROVIDER_IDENTITY);
    kill_pid(exporter);
    double since = runtime_now_milliseconds();
    double last_answered = since;
    while (is_answered(text, sizeof text) && last_answered - since < STOP_ALLOWANCE) {
        last_answered = runtime_now_milliseconds();
        runtime_pause_milliseconds(20);
    }
    CHECK(last_answered - since < STOP_ALLOWANCE);
    printf("with no launcher left, the front door last answered %.0f ms after its exporter died\n", last_answered - since);
    window next;
    open_window(&world, &next, "next");
    close_window(&world, &next);
    release_application(&world, "one");
    end_world(&world);
}

static void two_launches_at_once_end_in_one_session(int times) {
    host_world world;
    window both[2];
    char tag[32];
    double longest = 0;
    install_session_world(&world, "together");
    for (int index = 0; index < times; index++) {
        double since = runtime_now_milliseconds();
        long process[2] = {0, 0};
        for (int at = 0; at < 2; at++) {
            snprintf(tag, sizeof tag, "pair-%d-%d", index, at);
            start_window(&world, &both[at], tag);
        }
        for (int at = 0; at < 2; at++) {
            CHECK(has_application(&world, &both[at], since));
            CHECK(reaches_the_provider(&process[at]));
            longest = both[at].started_after > longest ? both[at].started_after : longest;
        }
        long exporter = layer_pid(&world, PROVIDER_IDENTITY);
        long front = layer_pid(&world, LOADER_ID);
        CHECK(process[0] == exporter && process[1] == exporter);
        CHECK(runtime_process_is_alive((double)front));
        close_window(&world, &both[0]);
        CHECK(reaches_the_provider(&process[0]) && process[0] == exporter);
        close_window(&world, &both[1]);
        if (index % 2 == 1) {
            expect_session_ended(&world, front, exporter);
        }
    }
    printf("%d pairs of launches at once, the slowest of them started after %.0f ms\n", times, longest);
    fflush(stdout);
    end_world(&world);
}

/** Points the second layer's hint at a later version of the contract's library, as a half finished update leaves it. */
static void hint_later_library(host_world *world) {
    char *folder = runtime_joined(world->base.root, "later-library");
    char *binary = runtime_joined(folder, file_name_of(NUMBERS_LATER_LIBRARY_PATH));
    char *declaration = runtime_joined(folder, "library.json");
    CHECK(spisor_make_directories(folder) == SPISOR_OK);
    copy_file(NUMBERS_LATER_LIBRARY_PATH, binary);
    copy_file(NUMBERS_DECLARATION_PATH, declaration);
    cJSON *hint = json_in(world->base.cache, "hosts/" SECOND_LANGUAGE "-host.json");
    cJSON *library = cJSON_GetObjectItemCaseSensitive(cJSON_GetObjectItemCaseSensitive(hint, "libraries"), HINTED_LIBRARY);
    cJSON_ReplaceItemInObjectCaseSensitive(library, "directory", cJSON_CreateString(folder));
    cJSON_ReplaceItemInObjectCaseSensitive(library, "binary", cJSON_CreateString(binary));
    char *text = cJSON_PrintUnformatted(hint);
    write_in(world->base.cache, "hosts/" SECOND_LANGUAGE "-host.json", text);
    cJSON_free(text);
    cJSON_Delete(hint);
    spisor_memory_release(declaration);
    spisor_memory_release(binary);
    spisor_memory_release(folder);
}

static void layers_holding_different_contracts_refuse_the_launch(void) {
    host_world world;
    window refused;
    install_session_world(&world, "mismatch");
    hint_later_library(&world);
    start_window(&world, &refused, "refused");
    CHECK(!has_application(&world, &refused, runtime_now_milliseconds()));
    release_application(&world, "refused");
    CHECK(launcher_answer(&refused) == 1);
    expect_contains(refused.launcher.err, "session.numbers", "a contract the layers hold differently");
    expect_contains(refused.launcher.err, SECOND_LANGUAGE, "the layer that provides it");
    program_free(&refused.launcher);
    end_world(&world);
}

static int is_asked(const char *only, const char *name) {
    return only == NULL || strcmp(only, name) == 0;
}

/** Each case, or with a word that one alone, repeated as often as the number after it says. */
int main(int count, char **arguments) {
    const char *only = count > 1 ? arguments[1] : NULL;
    int times = count > 2 ? atoi(arguments[2]) : 4;
    user_path_guard guard;
#if defined(_WIN32)
    WSADATA data;
    WSAStartup(MAKEWORD(2, 2), &data);
#endif
    guard_user_path(&guard);
    if (is_asked(only, "reopen")) {
        a_closed_application_reopens_whichever_layer_left(times);
    }
    if (is_asked(only, "killed")) {
        a_window_opened_right_after_a_layer_was_killed_is_whole(PROVIDER_IDENTITY, "exporter-killed");
        a_window_opened_right_after_a_layer_was_killed_is_whole(LOADER_ID, "front-killed");
    }
    if (is_asked(only, "open")) {
        an_open_window_goes_on_after_a_layer_was_killed(PROVIDER_IDENTITY, "open-exporter");
        an_open_window_goes_on_after_a_layer_was_killed(LOADER_ID, "open-front");
    }
    if (is_asked(only, "silent")) {
        a_window_whose_launcher_died_fails_once_its_exporter_did();
    }
    if (is_asked(only, "together")) {
        two_launches_at_once_end_in_one_session(times);
    }
    if (is_asked(only, "mismatch")) {
        layers_holding_different_contracts_refuse_the_launch();
    }
    expect_user_path_unchanged(&guard);
    return check_summary("session_life_test");
}
