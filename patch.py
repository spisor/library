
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

def patch(f, pairs):
    s = open(f, newline='').read().replace('\r\n', '\n')
    for a, b in pairs:
        assert s.count(a) == 1, (f, s.count(a), a)
        s = s.replace(a, b)
    last = [m.end() for m in re.finditer(r'^#include <[^>]+>\n', s, re.M) if s.count('#if', 0, m.start()) <= s.count('#endif', 0, m.start()) + 0]
    i = last[-1] if last else s.index('#include')
    open(f, 'w', newline='').write('#define _GNU_SOURCE\n' + s[:i] + TRACE + s[i:])
patch('siblings/c/src/program/texts.c', [("""    if (log->write == NULL) {
        return;
    }
    va_start(listed, format);
    vsnprintf(line, sizeof line, format, listed);
    va_end(listed);
""", """    va_start(listed, format);
    vsnprintf(line, sizeof line, format, listed);
    va_end(listed);
    trace_wire("SAYS %s", line);
    if (log->write == NULL) {
        return;
    }
""")])
patch('runtime/src/processes.c', [("""        return replaced_answer();
    }
    runtime_keep""", """        trace_wire("PRUNE replaced by %.0f", record->pid);
        return replaced_answer();
    }
    trace_wire("PRUNE %s holders %zu first %.0f", path, record->count, record->count > 0 ? record->holders[0] : 0);
    runtime_keep"""), ("""    if (unheld) {
        record->pid = NAN;""", """    trace_wire("PRUNE unheld %d of %zu", unheld, record->count);
    if (unheld) {
        record->pid = NAN;""")])
patch('runtime/src/process_alive.c', [("""int runtime_end_process(double pid, double started) {
""", """int runtime_end_process(double pid, double started) {
    trace_wire("END PROCESS %.0f", pid);
""")])
patch('host/src/session_forming.c', [
("    session->waited_enough = 0;\n    return form", "    session->waited_enough = 0;\n    trace_wire(\"LAUNCH attempt again %d for %.0f\", is_again, host_forming_milliseconds(session));\n    return form"),
("    session->outdated = 0;\n    spisor_unlock(lock);", "    trace_wire(\"LAUNCH formed %d outdated %.0f\", formed, session->outdated);\n    session->outdated = 0;\n    spisor_unlock(lock);"),
("static int is_left_out(const launch_session *session, const cJSON *layer) {\n", "static int is_left_out(const launch_session *session, const cJSON *layer) {\n"),
("        *refusal = timeout_refusal(session, waited);", """        const cJSON *each;
        cJSON_ArrayForEach(each, session->layers) {
            runtime_layer_look seen;
            runtime_look_at_layer(session->context->state, host_layer_identity(each), &seen);
            char *text = cJSON_PrintUnformatted(seen.record);
            trace_wire("LAUNCH TIMEOUT waited %s: %s life %d pid %.0f mine %.0f record %.700s", waited, host_layer_identity(each), (int)seen.life, seen.pid, pid_of(session, each), text == NULL ? "none" : text);
            cJSON_free(text);
            runtime_end_look(&seen);
        }
        *refusal = timeout_refusal(session, waited);"""),
])
patch('runtime/src/host_run_session.c', [
("    int gone = is_predecessor_gone(run, PREDECESSOR_MILLISECONDS, 1);\n", "    trace_wire(\"RUN %s awaits its predecessor\", run->run_id);\n    int gone = is_predecessor_gone(run, PREDECESSOR_MILLISECONDS, 1);\n    trace_wire(\"RUN %s predecessor gone %d\", run->run_id, gone);\n"),
("    return found == EXPORTER_READY && cJSON", "    trace_wire(\"RUN %s exporter state %d\", run->run_id, (int)found);\n    return found == EXPORTER_READY && cJSON"),
])
patch('runtime/src/processes_ready.c', [
("    spisor_status written = path == NULL ?", "    trace_wire(\"READY publish %s planned %d refused %s\", publication->host_id, publication->planned, publication->refused == NULL ? \"no\" : publication->refused);\n    spisor_status written = path == NULL ?"),
("    cJSON *record = path == NULL ? NULL : runtime_read_node_json(path, &out_of_memory);\n    if (is_written_by(record, pid) && !is_ref", "    cJSON *record = path == NULL ? NULL : runtime_read_node_json(path, &out_of_memory);\n    trace_wire(\"READY withdraw %s\", host_id);\n    if (is_written_by(record, pid) && !is_ref"),
])
patch('siblings/c/src/program/run.c', [
("    carry_out_the_plan(run);\n", "    trace_wire(\"PROGRAM starts\");\n    carry_out_the_plan(run);\n    trace_wire(\"PROGRAM plan over\");\n"),
("    program_release_every_plugin(run);\n", "    trace_wire(\"PROGRAM stopped serving\");\n    program_release_every_plugin(run);\n    trace_wire(\"PROGRAM released plugins\");\n"),
("    program_end_crossing(run);\n", "    trace_wire(\"PROGRAM idle\");\n    program_end_crossing(run);\n    trace_wire(\"PROGRAM crossing ended\");\n"),
("    program_await_imports(run);\n", "    program_await_imports(run);\n    trace_wire(\"PROGRAM imports settled\");\n"),
("    program_activate_every_plugin(run);\n", "    program_activate_every_plugin(run);\n    trace_wire(\"PROGRAM activated\");\n"),
("    if (!tells_started(run)) {", "    int told = tells_started(run);\n    trace_wire(\"PROGRAM started %d\", told);\n    if (!told) {"),
])
