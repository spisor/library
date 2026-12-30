#include "open_requests.h"

#include <winsock2.h>
#include <ws2ipdef.h>
#include <windows.h>
#include <iphlpapi.h>
#include <stdio.h>

#include "allocation.h"

/** A table the system fills grows between being measured and read, so it is asked for with room and again. */
#define TABLE_ATTEMPTS 5
#define SPARE_BYTES 4096

/** Every TCP connection and listener of the address family, freed; NULL when it cannot be read. */
static void *tcp_table(ULONG family, int *out_of_memory) {
    DWORD size = 0;
    DWORD answered = GetExtendedTcpTable(NULL, &size, FALSE, family, TCP_TABLE_OWNER_PID_ALL, 0);
    void *table = NULL;
    for (int attempt = 0; answered == ERROR_INSUFFICIENT_BUFFER && attempt < TABLE_ATTEMPTS; attempt++) {
        spisor_memory_release(table);
        size += SPARE_BYTES;
        table = spisor_memory_allocate(size);
        answered = table == NULL ? ERROR_OUTOFMEMORY
                                 : GetExtendedTcpTable(table, &size, FALSE, family, TCP_TABLE_OWNER_PID_ALL, 0);
    }
    *out_of_memory = *out_of_memory || answered == ERROR_OUTOFMEMORY;
    if (answered != NO_ERROR) {
        spisor_memory_release(table);
        table = NULL;
    }
    return table;
}

/** A client that is done sending may still read its answer. */
static int is_connected(DWORD state) {
    return state == MIB_TCP_STATE_ESTAB || state == MIB_TCP_STATE_CLOSE_WAIT;
}

/** Adds whoever is connected at address, of length bytes, and port to peers; 0 when memory runs out. */
static int add_peer(cJSON *peers, const void *address, size_t length, DWORD port, int *out_of_memory) {
    char peer[64];
    size_t used = 0;
    for (size_t index = 0; index < length; index++) {
        used += (size_t)snprintf(peer + used, sizeof peer - used, "%02x", ((const unsigned char *)address)[index]);
    }
    snprintf(peer + used, sizeof peer - used, ":%lu", (unsigned long)port);
    return runtime_add_peer(peers, peer, out_of_memory);
}

static int is_ipv4_listener(const MIB_TCPTABLE_OWNER_PID *table, DWORD pid, DWORD port) {
    for (DWORD index = 0; index < table->dwNumEntries; index++) {
        const MIB_TCPROW_OWNER_PID *row = &table->table[index];
        if (row->dwOwningPid == pid && row->dwState == MIB_TCP_STATE_LISTEN && row->dwLocalPort == port) {
            return 1;
        }
    }
    return 0;
}

static int add_ipv4_peers(cJSON *peers, const MIB_TCPTABLE_OWNER_PID *table, DWORD pid, int *out_of_memory) {
    int added = 1;
    for (DWORD index = 0; added && index < table->dwNumEntries; index++) {
        const MIB_TCPROW_OWNER_PID *row = &table->table[index];
        if (row->dwOwningPid == pid && is_connected(row->dwState) && is_ipv4_listener(table, pid, row->dwLocalPort)) {
            added = add_peer(peers, &row->dwRemoteAddr, sizeof row->dwRemoteAddr, row->dwRemotePort, out_of_memory);
        }
    }
    return added;
}

static int is_ipv6_listener(const MIB_TCP6TABLE_OWNER_PID *table, DWORD pid, DWORD port) {
    for (DWORD index = 0; index < table->dwNumEntries; index++) {
        const MIB_TCP6ROW_OWNER_PID *row = &table->table[index];
        if (row->dwOwningPid == pid && row->dwState == MIB_TCP_STATE_LISTEN && row->dwLocalPort == port) {
            return 1;
        }
    }
    return 0;
}

static int add_ipv6_peers(cJSON *peers, const MIB_TCP6TABLE_OWNER_PID *table, DWORD pid, int *out_of_memory) {
    int added = 1;
    for (DWORD index = 0; added && index < table->dwNumEntries; index++) {
        const MIB_TCP6ROW_OWNER_PID *row = &table->table[index];
        if (row->dwOwningPid == pid && is_connected(row->dwState) && is_ipv6_listener(table, pid, row->dwLocalPort)) {
            added = add_peer(peers, row->ucRemoteAddr, sizeof row->ucRemoteAddr, row->dwRemotePort, out_of_memory);
        }
    }
    return added;
}

cJSON *runtime_connected_peers(double pid, int *out_of_memory) {
    *out_of_memory = 0;
    MIB_TCPTABLE_OWNER_PID *ipv4 = tcp_table(AF_INET, out_of_memory);
    MIB_TCP6TABLE_OWNER_PID *ipv6 = tcp_table(AF_INET6, out_of_memory);
    cJSON *peers = ipv4 == NULL ? NULL : cJSON_CreateObject();
    *out_of_memory = *out_of_memory || (ipv4 != NULL && peers == NULL);
    int told = peers != NULL && add_ipv4_peers(peers, ipv4, (DWORD)pid, out_of_memory) &&
               (ipv6 == NULL || add_ipv6_peers(peers, ipv6, (DWORD)pid, out_of_memory));
    if (!told || *out_of_memory) {
        cJSON_Delete(peers);
        peers = NULL;
    }
    spisor_memory_release(ipv4);
    spisor_memory_release(ipv6);
    return peers;
}
