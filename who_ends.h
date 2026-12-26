/* Probe only: logs every signal this project's code sends that is more than a question. */
#ifndef WHO_ENDS_H
#define WHO_ENDS_H
#if defined(__APPLE__) && !defined(__ASSEMBLER__)
#pragma clang diagnostic ignored "-Wdeprecated-declarations"
#pragma clang diagnostic ignored "-Wpedantic"
#include <errno.h>
#include <fcntl.h>
#include <libproc.h>
#include <signal.h>
#include <stdio.h>
#include <stdlib.h>
#include <sys/time.h>
#include <sys/wait.h>
#include <unistd.h>

__attribute__((unused)) static void who_note(const char *what, int target, int signal_number, const char *file, int line, int result) {
    char path[PROC_PIDPATHINFO_MAXSIZE] = "";
    char text[PROC_PIDPATHINFO_MAXSIZE + 600];
    struct timeval now;
    int kept = errno;
    gettimeofday(&now, NULL);
    if (target > 0) {
        proc_pidpath(target, path, sizeof path);
    }
    int length = snprintf(text, sizeof text, "%ld.%06d %s by %d (%s, parent %d) target %d signal %d answer %d at %s:%d image %s\n",
                          (long)now.tv_sec, (int)now.tv_usec, what, (int)getpid(), getprogname(), (int)getppid(), target,
                          signal_number, result, file, line, path);
    int log = open("/tmp/who/kills.txt", O_WRONLY | O_CREAT | O_APPEND | O_CLOEXEC, 0666);
    if (log >= 0) {
        (void)!write(log, text, (size_t)length);
        close(log);
    }
    errno = kept;
}

__attribute__((unused)) static int who_kill(pid_t target, int signal_number, const char *file, int line) {
    if (signal_number != 0) {
        who_note("kill", (int)target, signal_number, file, line, 0);
    }
    return kill(target, signal_number);
}
#define kill(target, signal_number) who_kill(target, signal_number, __FILE__, __LINE__)
#endif
#endif
