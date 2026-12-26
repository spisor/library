#define _POSIX_C_SOURCE 200809L

#include "cli/stops.h"

#include <signal.h>
#include <string.h>

#define TAKEN_SIGNALS 3
#define SIGNAL_EXIT_BASE 128

static const int taken_signals[TAKEN_SIGNALS] = {SIGINT, SIGHUP, SIGTERM};
static struct sigaction previous[TAKEN_SIGNALS];
static volatile sig_atomic_t asked = 0;

static void note_stop(int signal_number) {
    asked = signal_number;
}

void cli_take_stops(void) {
    for (int index = 0; index < TAKEN_SIGNALS; index++) {
        struct sigaction action;
        memset(&action, 0, sizeof action);
        action.sa_handler = note_stop;
        sigemptyset(&action.sa_mask);
        sigaction(taken_signals[index], NULL, &previous[index]);
        if (previous[index].sa_handler != SIG_IGN) {
            sigaction(taken_signals[index], &action, NULL);
        }
    }
}

static void go_on(int signal_number) {
    (void)signal_number;
}

/** @implNote A handler, since a signal that is ignored stays so in every process started from here. */
void cli_outlive_readers(void) {
    struct sigaction action;
    memset(&action, 0, sizeof action);
    action.sa_handler = go_on;
    action.sa_flags = SA_RESTART;
    sigemptyset(&action.sa_mask);
    sigaction(SIGPIPE, &action, NULL);
}

void cli_ask_to_stop(void) {
    asked = SIGTERM;
}

int cli_stop_code(void) {
    return asked == 0 ? 0 : SIGNAL_EXIT_BASE + (int)asked;
}

void cli_give_stops_back(void) {
    for (int index = 0; index < TAKEN_SIGNALS; index++) {
        sigaction(taken_signals[index], &previous[index], NULL);
    }
}
