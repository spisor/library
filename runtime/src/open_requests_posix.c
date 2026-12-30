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
/** The client is done sending, but may still read its answer. */
#define CLOSE_WAIT 0x08
#define LISTENING 0x0A
#define LINE_CAPACITY 512

/** The inodes of the sockets a process has open. */
typedef struct open_sockets {
    unsigned long *inodes;
    size_t count;
} open_sockets;

/** One line of /proc/net/tcp: the port of this side, who is at the other, the connection's state and its socket. */
typedef struct tcp_line {
    unsigned port;
    char peer[48];
    unsigned state;
    unsigned long inode;
} tcp_line;

static int add_socket(open_sockets *sockets, unsigned long inode, int *out_of_memory) {
    unsigned long *grown = spisor_memory_reallocate(sockets->inodes, (sockets->count + 1) * sizeof *grown);
    if (grown == NULL) {
        *out_of_memory = 1;
        return 0;
    }
    sockets->inodes = grown;
    grown[sockets->count++] = inode;
    return 1;
}

/** Reads the sockets pid has open; 0 when they cannot be read. */
static int read_sockets(double pid, open_sockets *sockets, int *out_of_memory) {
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
            read_all = add_socket(sockets, inode, out_of_memory);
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

/** The next line of table about one of sockets that listens, or for port not 0 is connected there; 0 for none. */
static int find_line(FILE *table, const open_sockets *sockets, unsigned port, tcp_line *found) {
    char line[LINE_CAPACITY];
    while (fgets(line, sizeof line, table) != NULL) {
        if (sscanf(line, "%*d: %*[0-9A-Fa-f]:%x %47s %x %*s %*s %*s %*u %*u %lu", &found->port, found->peer, &found->state,
                   &found->inode) == 4 &&
            (port == 0 ? found->state == LISTENING
                       : found->port == port && (found->state == ESTABLISHED || found->state == CLOSE_WAIT)) &&
            has_socket(sockets, found->inode)) {
            return 1;
        }
    }
    return 0;
}

/** Adds everyone connected by the table at path to port, where one of sockets listens; 0 when that cannot be read. */
static int add_peers_at(cJSON *peers, const char *path, const open_sockets *sockets, unsigned port,
                        int *out_of_memory) {
    FILE *connections = fopen(path, "r");
    tcp_line open;
    int added = connections != NULL;
    while (added && find_line(connections, sockets, port, &open)) {
        added = runtime_add_peer(peers, open.peer, out_of_memory);
    }
    if (connections != NULL) {
        fclose(connections);
    }
    return added;
}

/** Adds everyone connected by the table of name to where one of sockets listens; 0 when that cannot be read. */
static int add_peers_in(cJSON *peers, double pid, const char *name, const open_sockets *sockets, int *out_of_memory) {
    char path[64];
    tcp_line listener;
    snprintf(path, sizeof path, "/proc/%.0f/net/%s", pid, name);
    FILE *listeners = fopen(path, "r");
    int added = listeners != NULL;
    while (added && find_line(listeners, sockets, 0, &listener)) {
        added = add_peers_at(peers, path, sockets, listener.port, out_of_memory);
    }
    if (listeners != NULL) {
        fclose(listeners);
    }
    return added;
}

/** @implNote A system without IPv6 has no table of it. */
cJSON *runtime_connected_peers(double pid, int *out_of_memory) {
    open_sockets sockets = {NULL, 0};
    cJSON *peers = cJSON_CreateObject();
    *out_of_memory = peers == NULL;
    int told = peers != NULL && read_sockets(pid, &sockets, out_of_memory) &&
               add_peers_in(peers, pid, "tcp", &sockets, out_of_memory);
    if (told) {
        (void)add_peers_in(peers, pid, "tcp6", &sockets, out_of_memory);
    }
    if (!told || *out_of_memory) {
        cJSON_Delete(peers);
        peers = NULL;
    }
    spisor_memory_release(sockets.inodes);
    return peers;
}

#elif defined(__APPLE__)

#include <libproc.h>
#include <sys/proc_info.h>

/** Reads descriptor of pid as a TCP socket; 0 when it is none. */
static int read_tcp(int pid, const struct proc_fdinfo *descriptor, struct tcp_sockinfo *read) {
    struct socket_fdinfo found;
    if (descriptor->proc_fdtype != PROX_FDTYPE_SOCKET ||
        proc_pidfdinfo(pid, descriptor->proc_fd, PROC_PIDFDSOCKETINFO, &found, (int)sizeof found) != (int)sizeof found ||
        found.psi.soi_kind != SOCKINFO_TCP) {
        return 0;
    }
    *read = found.psi.soi_proto.pri_tcp;
    return 1;
}

static int is_listener(int pid, const struct proc_fdinfo *descriptors, size_t count, int port) {
    for (size_t index = 0; index < count; index++) {
        struct tcp_sockinfo tcp;
        if (read_tcp(pid, &descriptors[index], &tcp) && tcp.tcpsi_state == TSI_S_LISTEN && tcp.tcpsi_ini.insi_lport == port) {
            return 1;
        }
    }
    return 0;
}

/** A client that is done sending may still read its answer. */
static int is_connected(const struct tcp_sockinfo *tcp) {
    return tcp->tcpsi_state == TSI_S_ESTABLISHED || tcp->tcpsi_state == TSI_S__CLOSE_WAIT;
}

static int add_peer(cJSON *peers, const struct in_sockinfo *socket, int *out_of_memory) {
    const unsigned char *address = (const unsigned char *)&socket->insi_faddr;
    char peer[64];
    size_t used = 0;
    for (size_t index = 0; index < sizeof socket->insi_faddr; index++) {
        used += (size_t)snprintf(peer + used, sizeof peer - used, "%02x", address[index]);
    }
    snprintf(peer + used, sizeof peer - used, ":%d", socket->insi_fport);
    return runtime_add_peer(peers, peer, out_of_memory);
}

cJSON *runtime_connected_peers(double pid, int *out_of_memory) {
    int size = proc_pidinfo((int)pid, PROC_PIDLISTFDS, 0, NULL, 0);
    struct proc_fdinfo *descriptors = size <= 0 ? NULL : spisor_memory_allocate((size_t)size);
    int filled = descriptors == NULL ? 0 : proc_pidinfo((int)pid, PROC_PIDLISTFDS, 0, descriptors, size);
    size_t count = filled <= 0 ? 0 : (size_t)filled / sizeof *descriptors;
    cJSON *peers = filled <= 0 ? NULL : cJSON_CreateObject();
    int added = peers != NULL;
    *out_of_memory = (size > 0 && descriptors == NULL) || (filled > 0 && peers == NULL);
    for (size_t index = 0; added && index < count; index++) {
        struct tcp_sockinfo tcp;
        if (read_tcp((int)pid, &descriptors[index], &tcp) && is_connected(&tcp) &&
            is_listener((int)pid, descriptors, count, tcp.tcpsi_ini.insi_lport)) {
            added = add_peer(peers, &tcp.tcpsi_ini, out_of_memory);
        }
    }
    if (!added) {
        cJSON_Delete(peers);
        peers = NULL;
    }
    spisor_memory_release(descriptors);
    return peers;
}

#else

cJSON *runtime_connected_peers(double pid, int *out_of_memory) {
    (void)pid;
    *out_of_memory = 0;
    return NULL;
}

#endif
