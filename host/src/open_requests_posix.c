#if defined(__APPLE__)
#define _DARWIN_C_SOURCE
#else
#define _POSIX_C_SOURCE 200809L
#endif

#include "open_requests.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "allocation.h"

#if defined(__linux__)

#include <dirent.h>
#include <unistd.h>

#define ESTABLISHED 0x01
#define LISTENING 0x0A
#define LINE_CAPACITY 512

/** The inodes of the sockets a process has open. */
typedef struct open_sockets {
    unsigned long *inodes;
    size_t count;
} open_sockets;

/** One line of /proc/net/tcp: the port of this side, the connection's state and its socket. */
typedef struct tcp_line {
    unsigned port;
    unsigned state;
    unsigned long inode;
} tcp_line;

static int add_socket(open_sockets *sockets, unsigned long inode) {
    unsigned long *grown = spisor_memory_reallocate(sockets->inodes, (sockets->count + 1) * sizeof *grown);
    if (grown == NULL) {
        return 0;
    }
    sockets->inodes = grown;
    grown[sockets->count++] = inode;
    return 1;
}

/** Reads the sockets pid has open; 0 when they cannot be read. */
static int read_sockets(double pid, open_sockets *sockets) {
    char folder[64];
    snprintf(folder, sizeof folder, "/proc/%.0f/fd", pid);
    DIR *descriptors = opendir(folder);
    int read_all = descriptors != NULL;
    const struct dirent *entry;
    while (read_all && (entry = readdir(descriptors)) != NULL) {
        char path[512];
        char target[64];
        unsigned long inode = 0;
        snprintf(path, sizeof path, "%s/%.255s", folder, entry->d_name);
        ssize_t length = readlink(path, target, sizeof target - 1);
        target[length < 0 ? 0 : length] = 0;
        if (sscanf(target, "socket:[%lu]", &inode) == 1) {
            read_all = add_socket(sockets, inode);
        }
    }
    if (descriptors != NULL) {
        closedir(descriptors);
    }
    return read_all;
}

static int has_socket(const open_sockets *sockets, unsigned long inode) {
    for (size_t index = 0; index < sockets->count; index++) {
        if (sockets->inodes[index] == inode) {
            return 1;
        }
    }
    return 0;
}

/** The next line of table about one of sockets in state, at port or, for 0, at any; 0 when there is none. */
static int find_line(FILE *table, const open_sockets *sockets, unsigned state, unsigned port, tcp_line *found) {
    char line[LINE_CAPACITY];
    while (fgets(line, sizeof line, table) != NULL) {
        if (sscanf(line, "%*d: %*[0-9A-Fa-f]:%x %*[0-9A-Fa-f]:%*x %x %*s %*s %*s %*u %*u %lu", &found->port, &found->state,
                   &found->inode) == 3 &&
            found->state == state && (port == 0 || found->port == port) && has_socket(sockets, found->inode)) {
            return 1;
        }
    }
    return 0;
}

/** Whether a connection stands at a port of the table where one of sockets listens; -1 when it cannot be read. */
static int has_open_in(double pid, const char *name, const open_sockets *sockets) {
    char path[64];
    tcp_line listener;
    tcp_line open;
    int is_open = 0;
    snprintf(path, sizeof path, "/proc/%.0f/net/%s", pid, name);
    FILE *listeners = fopen(path, "r");
    if (listeners == NULL) {
        return -1;
    }
    while (!is_open && find_line(listeners, sockets, LISTENING, 0, &listener)) {
        FILE *connections = fopen(path, "r");
        is_open = connections != NULL && find_line(connections, sockets, ESTABLISHED, listener.port, &open);
        if (connections != NULL) {
            fclose(connections);
        }
    }
    fclose(listeners);
    return is_open;
}

int host_has_open_requests(double pid) {
    open_sockets sockets = {NULL, 0};
    int open = read_sockets(pid, &sockets) ? has_open_in(pid, "tcp", &sockets) : -1;
    if (open == 0 && has_open_in(pid, "tcp6", &sockets) == 1) {
        open = 1;
    }
    spisor_memory_release(sockets.inodes);
    return open;
}

#elif defined(__APPLE__)

#include <libproc.h>
#include <sys/proc_info.h>

/** The port of this side and the state of descriptor of pid when it is a TCP socket; 0 when it is none. */
static int read_tcp(int pid, const struct proc_fdinfo *descriptor, int *port, int *state) {
    struct socket_fdinfo found;
    if (descriptor->proc_fdtype != PROX_FDTYPE_SOCKET ||
        proc_pidfdinfo(pid, descriptor->proc_fd, PROC_PIDFDSOCKETINFO, &found, (int)sizeof found) != (int)sizeof found ||
        found.psi.soi_kind != SOCKINFO_TCP) {
        return 0;
    }
    *port = found.psi.soi_proto.pri_tcp.tcpsi_ini.insi_lport;
    *state = found.psi.soi_proto.pri_tcp.tcpsi_state;
    return 1;
}

static int has_state_at(int pid, const struct proc_fdinfo *descriptors, size_t count, int wanted, int at) {
    for (size_t index = 0; index < count; index++) {
        int port = 0;
        int state = 0;
        if (read_tcp(pid, &descriptors[index], &port, &state) && state == wanted && port == at) {
            return 1;
        }
    }
    return 0;
}

int host_has_open_requests(double pid) {
    int size = proc_pidinfo((int)pid, PROC_PIDLISTFDS, 0, NULL, 0);
    struct proc_fdinfo *descriptors = size <= 0 ? NULL : spisor_memory_allocate((size_t)size);
    int filled = descriptors == NULL ? 0 : proc_pidinfo((int)pid, PROC_PIDLISTFDS, 0, descriptors, size);
    size_t count = filled <= 0 ? 0 : (size_t)filled / sizeof *descriptors;
    int open = filled <= 0 ? -1 : 0;
    for (size_t index = 0; open == 0 && index < count; index++) {
        int port = 0;
        int state = 0;
        open = read_tcp((int)pid, &descriptors[index], &port, &state) && state == TSI_S_ESTABLISHED &&
               has_state_at((int)pid, descriptors, count, TSI_S_LISTEN, port);
    }
    spisor_memory_release(descriptors);
    return open;
}

#else

int host_has_open_requests(double pid) {
    (void)pid;
    return -1;
}

#endif
