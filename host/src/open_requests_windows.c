#include "open_requests.h"

#include <winsock2.h>
#include <ws2ipdef.h>
#include <windows.h>
#include <iphlpapi.h>

#include "allocation.h"

/** A table the system fills grows between being measured and read, so it is asked for with room and again. */
#define TABLE_ATTEMPTS 5
#define SPARE_BYTES 4096

/** Every TCP connection and listener of the address family, freed; NULL when it cannot be read. */
static void *tcp_table(ULONG family) {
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
    if (answered != NO_ERROR) {
        spisor_memory_release(table);
        table = NULL;
    }
    return table;
}

static int has_open_ipv4(const MIB_TCPTABLE_OWNER_PID *table, DWORD pid) {
    for (DWORD index = 0; index < table->dwNumEntries; index++) {
        const MIB_TCPROW_OWNER_PID *open = &table->table[index];
        for (DWORD other = 0; open->dwOwningPid == pid && open->dwState == MIB_TCP_STATE_ESTAB && other < table->dwNumEntries;
             other++) {
            const MIB_TCPROW_OWNER_PID *listener = &table->table[other];
            if (listener->dwOwningPid == pid && listener->dwState == MIB_TCP_STATE_LISTEN &&
                listener->dwLocalPort == open->dwLocalPort) {
                return 1;
            }
        }
    }
    return 0;
}

static int has_open_ipv6(const MIB_TCP6TABLE_OWNER_PID *table, DWORD pid) {
    for (DWORD index = 0; index < table->dwNumEntries; index++) {
        const MIB_TCP6ROW_OWNER_PID *open = &table->table[index];
        for (DWORD other = 0; open->dwOwningPid == pid && open->dwState == MIB_TCP_STATE_ESTAB && other < table->dwNumEntries;
             other++) {
            const MIB_TCP6ROW_OWNER_PID *listener = &table->table[other];
            if (listener->dwOwningPid == pid && listener->dwState == MIB_TCP_STATE_LISTEN &&
                listener->dwLocalPort == open->dwLocalPort) {
                return 1;
            }
        }
    }
    return 0;
}

int host_has_open_requests(double pid) {
    MIB_TCPTABLE_OWNER_PID *ipv4 = tcp_table(AF_INET);
    MIB_TCP6TABLE_OWNER_PID *ipv6 = tcp_table(AF_INET6);
    int open = (ipv4 != NULL && has_open_ipv4(ipv4, (DWORD)pid)) || (ipv6 != NULL && has_open_ipv6(ipv6, (DWORD)pid));
    int is_told = ipv4 != NULL;
    spisor_memory_release(ipv4);
    spisor_memory_release(ipv6);
    return open ? 1 : is_told ? 0 : -1;
}
