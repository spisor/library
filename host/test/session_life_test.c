/**
 * @file
 * The life of a session of two layers whose front door calls a provider in the other, through spisor-host launch: closed
 * and reopened, each layer killed, two launches at once, and layers whose contracts differ. The front door listens at a
 * fixed port, as forebay's proxy does, and an application reaches the provider only through it, so each window is judged
 * by what its application would be answered.
 */

#include "session/session_world.h"
#include "recorded_hints.h"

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
    cJSON *hint = recorded_hint(world->base.cache, SECOND_LANGUAGE "-host");
    cJSON *library = cJSON_GetObjectItemCaseSensitive(cJSON_GetObjectItemCaseSensitive(hint, "libraries"), HINTED_LIBRARY);
    cJSON_ReplaceItemInObjectCaseSensitive(library, "directory", cJSON_CreateString(folder));
    cJSON_ReplaceItemInObjectCaseSensitive(library, "binary", cJSON_CreateString(binary));
    char *text = cJSON_PrintUnformatted(hint);
    record_hint(world->base.cache, SECOND_LANGUAGE "-host", text);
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
