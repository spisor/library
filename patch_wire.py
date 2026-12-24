
import re
B='siblings/standard/src/'
def sub(f, pairs):
    s=open(B+f,newline='').read().replace('\r\n','\n')
    for a,b in pairs:
        assert s.count(a)==1,(f,s.count(a),a); s=s.replace(a,b)
    open(B+f,'w',newline='').write(s)
TRACE="""
#include <errno.h>
#include <stdarg.h>
#include <stdio.h>
#include <time.h>
#include <unistd.h>
static void trace_wire(const char *format, ...) {
    char path[64];
    struct timespec now;
    va_list values;
    int kept = errno;
    snprintf(path, sizeof path, "/tmp/wire/%d.log", (int)getpid());
    FILE *file = fopen(path, "ae");
    if (file == NULL) { errno = kept; return; }
    clock_gettime(CLOCK_REALTIME, &now);
    fprintf(file, "%lld.%06ld pid %d errno %d ", (long long)now.tv_sec, now.tv_nsec / 1000, (int)getpid(), kept);
    va_start(values, format);
    vfprintf(file, format, values);
    va_end(values);
    fputc('\\n', file);
    fclose(file);
    errno = kept;
}
"""
s=open(B+'wire_pump.c',newline='').read().replace('\r\n','\n')
i=s.index('#include <string.h>\n')+len('#include <string.h>\n'); s='#define _GNU_SOURCE\n'+s[:i]+TRACE+s[i:]
def r(a,b):
    global s
    assert s.count(a)==1,(s.count(a),a); s=s.replace(a,b)
r("""    if (outcome == WEIVEL_STANDARD_WIRE_ENGINE_PAUSE) {
        note_pause(connection);""","""    if (outcome != WEIVEL_STANDARD_WIRE_ENGINE_DONE) { trace_wire("feed %llu export %llu outcome %u length %zu", (unsigned long long)connection->id, (unsigned long long)connection->export_id, (unsigned)outcome, length); }
    if (outcome == WEIVEL_STANDARD_WIRE_ENGINE_PAUSE) {
        note_pause(connection);""")
r("""    return weivel_standard_wire_receive_some(connection->transport, connection->chunk, READ_CHUNK, &received) ==
               WEIVEL_STANDARD_WIRE_DONE &&
           feed(connection, connection->chunk, received);""","""    errno = 0;
    weivel_standard_wire_outcome read = weivel_standard_wire_receive_some(connection->transport, connection->chunk, READ_CHUNK, &received);
    trace_wire("read %llu export %llu outcome %u bytes %zu", (unsigned long long)connection->id, (unsigned long long)connection->export_id, (unsigned)read, received);
    return read == WEIVEL_STANDARD_WIRE_DONE && feed(connection, connection->chunk, received);""")
r("""        if (!sent || taken == WEIVEL_STANDARD_WIRE_ENGINE_ENDED) {""","""        if (!sent || taken == WEIVEL_STANDARD_WIRE_ENGINE_ENDED) {
            trace_wire("writer of %llu interrupts, sent %d taken %u", (unsigned long long)connection->id, sent, (unsigned)taken);""")
r("""    if (!started) {
        pump""","""    trace_wire("opened %llu export %llu started %d chunk %d", (unsigned long long)opened, (unsigned long long)export_id, started, outcome == WEIVEL_STANDARD_WIRE_ENGINE_DONE);
    if (!started) {
        pump""")
r("""    outcome = pump->api->end(pump->engine, id, WEIVEL_STANDARD_WIRE_ENGINE_WHY_HOST, NULL);""","""    trace_wire("pump_end %llu", (unsigned long long)id);
    outcome = pump->api->end(pump->engine, id, WEIVEL_STANDARD_WIRE_ENGINE_WHY_HOST, NULL);""")
r("""        interrupt_transport(connection);
        pump->api->end(""","""        trace_wire("stop %llu", (unsigned long long)connection->id);
        interrupt_transport(connection);
        pump->api->end(""")
r("""        if (outcome == WEIVEL_STANDARD_WIRE_END_OF_STREAM) {
            return;""","""        trace_wire("accept outcome %u", (unsigned)outcome);
        if (outcome == WEIVEL_STANDARD_WIRE_END_OF_STREAM) {
            return;""")
r("""    if (outcome != WEIVEL_STANDARD_WIRE_ENGINE_DONE) {
        free_connection_record(connection);""","""    if (outcome != WEIVEL_STANDARD_WIRE_ENGINE_DONE) {
        trace_wire("not opened, outcome %u", (unsigned)outcome);
        free_connection_record(connection);""")
r("""    written = weivel""" if 0 else """        written = weivel_standard_wire_try_send(transport, bytes, length);""","""        errno = 0;
        written = weivel_standard_wire_try_send(transport, bytes, length);
        trace_wire("try_send %llu %zu of %zu", (unsigned long long)connection->id, written, length);""")
open(B+'wire_pump.c','w',newline='').write(s)
