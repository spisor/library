#if defined(__linux__)
#define _GNU_SOURCE
#elif defined(__APPLE__)
#define _DARWIN_C_SOURCE
#elif !defined(_WIN32)
#define _POSIX_C_SOURCE 200809L
#endif

#include "secret_pipe.h"

#include <stdint.h>
#include <string.h>

#include "allocation.h"
#include "json_service.h"
#include "naula/json.h"
#include "spisor/definition.h"

/** What cJSON_PrintPreallocated asks for beyond the text it writes. */
#define PRINT_MARGIN 8
#define BUFFER_SIZE (RUNTIME_SECRETS_LIMIT + PRINT_MARGIN)

#define TOO_LONG_MESSAGE "the secrets given to the action are longer than 65536 bytes together"
#define TOO_LONG_FIX "give the action a shorter secret, or the path of a file that holds it"
#define NO_PIPE_MESSAGE "the action's secrets could not be handed to it: the system made no pipe that holds them"
#define NO_PIPE_FIX "close other programs, then run the action again"
#define NOT_HANDED_MESSAGE "the action takes a secret, and none was handed to it through its standard input"
#define NOT_HANDED_FIX "run it with spisor-host action, which asks for the secret and hands it over"

#if defined(_WIN32)
#include <windows.h>

static int make_filled(const char *text, size_t length, runtime_secret_pipe *pipe) {
    HANDLE read_end = NULL;
    HANDLE write_end = NULL;
    DWORD unblocking = PIPE_READMODE_BYTE | PIPE_NOWAIT;
    DWORD written = 0;
    if (!CreatePipe(&read_end, &write_end, NULL, (DWORD)length)) {
        return 0;
    }
    int filled = SetNamedPipeHandleState(write_end, &unblocking, NULL, NULL) &&
                 WriteFile(write_end, text, (DWORD)length, &written, NULL) && written == length &&
                 SetHandleInformation(read_end, HANDLE_FLAG_INHERIT, HANDLE_FLAG_INHERIT);
    CloseHandle(write_end);
    if (!filled) {
        CloseHandle(read_end);
        return 0;
    }
    pipe->read_end = read_end;
    return 1;
}

void runtime_close_secret_pipe(runtime_secret_pipe *pipe) {
    if (pipe->read_end != NULL) {
        CloseHandle(pipe->read_end);
        pipe->read_end = NULL;
    }
}

static int is_handed_pipe(void) {
    return GetFileType(GetStdHandle(STD_INPUT_HANDLE)) == FILE_TYPE_PIPE;
}

/** Reads at most size bytes of standard input, 0 at its end; -1 when it cannot be read. */
static long read_input(char *buffer, size_t size) {
    DWORD read = 0;
    if (ReadFile(GetStdHandle(STD_INPUT_HANDLE), buffer, (DWORD)size, &read, NULL)) {
        return (long)read;
    }
    return GetLastError() == ERROR_BROKEN_PIPE ? 0 : -1;
}

#else
#include <errno.h>
#include <fcntl.h>
#include <sys/socket.h>
#include <sys/stat.h>
#include <unistd.h>

#define LOWEST_FREE_DESCRIPTOR 3
#if defined(MSG_NOSIGNAL)
#define SEND_FLAGS (MSG_NOSIGNAL | MSG_DONTWAIT)
#else
#define SEND_FLAGS MSG_DONTWAIT
#endif

static void close_ends(const int ends[2]) {
    for (int index = 0; index < 2; index++) {
        if (ends[index] >= 0) {
            close(ends[index]);
        }
    }
}

/**
 * Moves descriptor past the standard ones, closing on exec; -1 when it cannot be.
 *
 * @implNote A process started with a standard stream closed is handed its number, on which the child's own streams are
 * set up.
 */
static int moved_past_standard(int descriptor) {
    int moved = fcntl(descriptor, F_DUPFD_CLOEXEC, LOWEST_FREE_DESCRIPTOR);
    close(descriptor);
    return moved;
}

static int open_ends(int ends[2]) {
#if defined(SOCK_CLOEXEC)
    int type = SOCK_STREAM | SOCK_CLOEXEC;
#else
    int type = SOCK_STREAM;
#endif
    if (socketpair(AF_UNIX, type, 0, ends) != 0) {
        return 0;
    }
    ends[0] = moved_past_standard(ends[0]);
    ends[1] = moved_past_standard(ends[1]);
    return ends[0] >= 0 && ends[1] >= 0;
}

/** Has both ends hold all the secrets unread; Darwin's hold 8 KiB on their own. */
static int widen(const int ends[2]) {
    int size = 2 * RUNTIME_SECRETS_LIMIT;
    return setsockopt(ends[1], SOL_SOCKET, SO_SNDBUF, &size, sizeof size) == 0 &&
           setsockopt(ends[0], SOL_SOCKET, SO_RCVBUF, &size, sizeof size) == 0;
}

static int send_whole(int descriptor, const char *text, size_t length) {
    size_t sent = 0;
    while (sent < length) {
        ssize_t now = send(descriptor, text + sent, length - sent, SEND_FLAGS);
        if (now <= 0 && !(now < 0 && errno == EINTR)) {
            return 0;
        }
        sent += now > 0 ? (size_t)now : 0;
    }
    return 1;
}

static int make_filled(const char *text, size_t length, runtime_secret_pipe *pipe) {
    int ends[2] = {-1, -1};
    if (!open_ends(ends) || !widen(ends) || !send_whole(ends[1], text, length)) {
        close_ends(ends);
        return 0;
    }
    close(ends[1]);
    pipe->read_end = ends[0];
    return 1;
}

void runtime_close_secret_pipe(runtime_secret_pipe *pipe) {
    if (pipe->read_end >= 0) {
        close(pipe->read_end);
        pipe->read_end = -1;
    }
}

static int is_handed_pipe(void) {
    struct stat found;
    return fstat(STDIN_FILENO, &found) == 0 && S_ISSOCK(found.st_mode);
}

/** Reads at most size bytes of standard input, 0 at its end; -1 when it cannot be read. */
static long read_input(char *buffer, size_t size) {
    ssize_t got;
    while ((got = read(STDIN_FILENO, buffer, size)) < 0 && errno == EINTR) {
    }
    return (long)got;
}

#endif

int runtime_open_secret_pipe(const cJSON *secrets, runtime_secret_pipe *pipe, cJSON **refusal) {
    char *text = spisor_memory_allocate(BUFFER_SIZE);
    if (text == NULL) {
        return 0;
    }
    int printed = cJSON_PrintPreallocated((cJSON *)secrets, text, BUFFER_SIZE, 0);
    int filled = printed && make_filled(text, strlen(text), pipe);
    spisor_overwrite(text, BUFFER_SIZE);
    spisor_memory_release(text);
    if (!printed) {
        *refusal = runtime_refusal(TOO_LONG_MESSAGE, TOO_LONG_FIX);
    } else if (!filled) {
        *refusal = runtime_refusal(NO_PIPE_MESSAGE, NO_PIPE_FIX);
    }
    return filled;
}

/** Whether secrets is an object of texts alone. */
static int are_texts(const cJSON *secrets) {
    const cJSON *secret;
    cJSON_ArrayForEach(secret, secrets) {
        if (!cJSON_IsString(secret)) {
            return 0;
        }
    }
    return cJSON_IsObject(secrets);
}

/** The object the length bytes of text hold; NULL when they hold none, or with *out_of_memory set. */
static cJSON *secrets_of(const char *text, size_t length, int *out_of_memory) {
    cJSON *secrets = NULL;
    *out_of_memory = naula_json_parse_keeping_last_value((const uint8_t *)text, length, &secrets,
                                                         &(const char *){NULL}) == NAULA_OUT_OF_MEMORY;
    if (secrets != NULL && !are_texts(secrets)) {
        cJSON_Delete(secrets);
        secrets = NULL;
    }
    return secrets;
}

cJSON *runtime_read_secret_pipe(cJSON **refusal) {
    char *text = is_handed_pipe() ? spisor_memory_allocate(BUFFER_SIZE) : NULL;
    int out_of_memory = text == NULL && is_handed_pipe();
    size_t length = 0;
    long got = text == NULL ? 0 : 1;
    while (got > 0 && length < BUFFER_SIZE) {
        got = read_input(text + length, BUFFER_SIZE - length);
        length += got > 0 ? (size_t)got : 0;
    }
    cJSON *secrets = text == NULL || got != 0 ? NULL : secrets_of(text, length, &out_of_memory);
    if (text != NULL) {
        spisor_overwrite(text, BUFFER_SIZE);
        spisor_memory_release(text);
    }
    if (secrets == NULL && !out_of_memory) {
        *refusal = runtime_refusal(NOT_HANDED_MESSAGE, NOT_HANDED_FIX);
    }
    return secrets;
}
