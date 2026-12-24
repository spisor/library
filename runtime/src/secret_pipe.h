#ifndef RUNTIME_SECRET_PIPE_H
#define RUNTIME_SECRET_PIPE_H

#include "cJSON.h"

/** The most bytes the secrets of one run take as compact JSON, which every pipe made here holds unread. */
#define RUNTIME_SECRETS_LIMIT 65536

/**
 * The end a child reads an action's secrets from as its standard input, already holding all of them and then its end,
 * so nothing waits for the child to read.
 *
 * @implNote A pair of sockets rather than a pipe on POSIX: Linux lets every process of the user open another's pipe
 * through /proc/<pid>/fd, and never a socket.
 */
typedef struct runtime_secret_pipe {
#if defined(_WIN32)
    void *read_end;
#else
    int read_end;
#endif
} runtime_secret_pipe;

/**
 * Fills a pipe with secrets, an object of texts; 1, or 0 with *refusal set when they are longer than
 * RUNTIME_SECRETS_LIMIT or no pipe holds them, or with it NULL when memory runs out. Closed with
 * runtime_close_secret_pipe once the child runs.
 */
int runtime_open_secret_pipe(const cJSON *secrets, runtime_secret_pipe *pipe, cJSON **refusal);

void runtime_close_secret_pipe(runtime_secret_pipe *pipe);

/**
 * The secrets this process was handed through its standard input, read to its end; NULL with *refusal set when it is no
 * pipe runtime_open_secret_pipe makes or holds no object of texts, or with it NULL when memory runs out.
 */
cJSON *runtime_read_secret_pipe(cJSON **refusal);

#endif
