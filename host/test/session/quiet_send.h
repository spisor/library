#ifndef HOST_TEST_SESSION_QUIET_SEND_H
#define HOST_TEST_SESSION_QUIET_SEND_H

/** @file Included after the system's socket headers, by the front door and by who asks it. */

/**
 * Sends the length bytes of text; whether all went out.
 *
 * @implNote On POSIX a send to an end that hung up otherwise ends the process with SIGPIPE. That is not ignored for the
 * whole process, as every program it starts would then ignore it too.
 */
static inline int send_quietly(socket_handle socket, const char *text, int length) {
#if defined(_WIN32)
    int flags = 0;
#elif defined(MSG_NOSIGNAL)
    int flags = MSG_NOSIGNAL;
#else
    int flags = 0;
    int on = 1;
    setsockopt(socket, SOL_SOCKET, SO_NOSIGPIPE, &on, sizeof on);
#endif
    return send(socket, text, length, flags) == length;
}

#endif
