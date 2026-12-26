#define _XOPEN_SOURCE 700
#if defined(__APPLE__)
#define _DARWIN_C_SOURCE
#endif

#include <fcntl.h>
#include <poll.h>
#include <stdlib.h>
#include <string.h>
#include <sys/ioctl.h>
#include <sys/wait.h>
#include <termios.h>
#include <unistd.h>

#include "check.h"
#include "cli/terminal_state.h"

/** @file The terminal a killed interface left as it drew on it is put back, and one that was left right is not touched. */

/** Makes a new pseudo-terminal this process's standard input and output; the end that reads what is written to it. */
static int take_terminal(void) {
    int controller = posix_openpt(O_RDWR | O_NOCTTY);
    CHECK(controller >= 0 && grantpt(controller) == 0 && unlockpt(controller) == 0);
    int terminal = open(ptsname(controller), O_RDWR | O_NOCTTY);
    CHECK(terminal >= 0 && dup2(terminal, 0) == 0 && dup2(terminal, 1) == 1);
    close(terminal);
    return controller;
}

static void draw_on_it(void) {
    struct termios settings;
    CHECK(tcgetattr(0, &settings) == 0);
    settings.c_lflag &= ~(tcflag_t)(ECHO | ICANON | ISIG);
    settings.c_iflag &= ~(tcflag_t)(ICRNL | IXON);
    CHECK(tcsetattr(0, TCSANOW, &settings) == 0);
}

/** Changes a flag no interface does, as a Mac sets PENDIN itself once a terminal reads by line again. */
static void mark_as_the_system_does(void) {
    struct termios settings;
    CHECK(tcgetattr(0, &settings) == 0);
    settings.c_lflag ^= (tcflag_t)NOFLSH;
    CHECK(tcsetattr(0, TCSANOW, &settings) == 0);
}

static int shows_typing(void) {
    struct termios settings;
    return tcgetattr(0, &settings) == 0 && (settings.c_lflag & ECHO) != 0 && (settings.c_lflag & ICANON) != 0;
}

/** Whether what was written to the terminal holds text; reads all of it. */
static int was_told(int controller, const char *text) {
    char written[256] = "";
    struct pollfd waiting = {controller, POLLIN, 0};
    ssize_t length = poll(&waiting, 1, 100) > 0 ? read(controller, written, sizeof written - 1) : 0;
    written[length < 0 ? 0 : length] = 0;
    return strstr(written, text) != NULL;
}

static void leaves_the_terminal_of_another_session_alone(void) {
    int controller = take_terminal();
    cli_terminal_state *kept = cli_keep_terminal();
    draw_on_it();
    cli_restore_terminal(kept);
    CHECK(!shows_typing() && !was_told(controller, "\033"));
    close(controller);
}

static void puts_its_own_terminal_back(void) {
    setsid();
    int controller = take_terminal();
    CHECK(ioctl(0, TIOCSCTTY, 0) == 0);
    cli_terminal_state *kept = cli_keep_terminal();
    CHECK(kept != NULL);
    draw_on_it();
    cli_restore_terminal(kept);
    CHECK(shows_typing());
    CHECK(was_told(controller, "\033[?1049l"));
    kept = cli_keep_terminal();
    mark_as_the_system_does();
    cli_restore_terminal(kept);
    CHECK(shows_typing() && !was_told(controller, "\033"));
    dup2(open("/dev/null", O_RDWR), 0);
    CHECK(cli_keep_terminal() == NULL);
}

int main(void) {
    int kept_output = dup(1);
    int status = 1;
    pid_t owner = fork();
    if (owner == 0) {
        puts_its_own_terminal_back();
        _exit(check_failures == 0 ? 0 : 1);
    }
    CHECK(waitpid(owner, &status, 0) == owner && status == 0);
    leaves_the_terminal_of_another_session_alone();
    dup2(kept_output, 1);
    return check_summary("terminal_state_test");
}
