#include "program/pages.h"

#include <string.h>

#include "cli/terminal_question.h"
#include "program/environment.h"
#include "program/service_refusal.h"
#include "program/state.h"
#include "spisor/definition.h"

#define DRAWING "terminal.pages.0"
#define DRAWING_REVISION 1
#define SIGNAL_CODE 128

static int is_drawable(const cJSON *environment) {
    const char *kind = spisor_program_variable(environment, "TERM");
    return cli_terminal_attached() && (kind == NULL || strcmp(kind, "dumb") != 0);
}

/** Opens the terminal and then the pages in it; 0 with *refusal set. */
static int open_terminal(spisor_program *program, const spisor_program_shown_pages *shown, cJSON **refusal) {
    const terminal_pages *drawing = program->drawing;
    terminal_options options = SPISOR_INIT(terminal_options);
    spisor_refusal why = SPISOR_INIT(spisor_refusal);
    const terminal_writer *writer = NULL;
    const terminal_program *pages = shown->prepare(shown->context, refusal);
    if (pages == NULL) {
        return 0;
    }
    options.name = shown->name;
    options.page = shown->page;
    spisor_status status = drawing->open(drawing->context, &options, pages, &program->terminal, &writer, &why);
    *refusal = status == SPISOR_OK ? NULL : spisor_program_service_refusal(shown->name, status, &why);
    drawing->release_refusal(drawing->context, &why);
    return status == SPISOR_OK && shown->open(shown->context, writer, refusal);
}

static int run_terminal(spisor_program *program, const spisor_program_shown_pages *shown, terminal_ending *ending,
                        cJSON **refusal) {
    const terminal_pages *drawing = program->drawing;
    spisor_refusal why = SPISOR_INIT(spisor_refusal);
    spisor_status status = drawing->run(drawing->context, program->terminal, ending, &why);
    *refusal = status == SPISOR_OK ? NULL : spisor_program_service_refusal(shown->name, status, &why);
    drawing->release_refusal(drawing->context, &why);
    return status == SPISOR_OK;
}

static void close_terminal(spisor_program *program) {
    if (program->terminal != NULL) {
        program->drawing->close(program->drawing->context, program->terminal);
    }
    program->terminal = NULL;
    program->drawing = NULL;
}

spisor_program_pages_outcome spisor_program_show_pages(spisor_program *program, const spisor_program_shown_pages *shown,
                                                       spisor_program_pages_ending *ending, cJSON **refusal) {
    terminal_ending ended = SPISOR_INIT(terminal_ending);
    *ending = (spisor_program_pages_ending){0, 0};
    *refusal = NULL;
    if (!is_drawable(spisor_program_environment(program))) {
        return SPISOR_PROGRAM_PAGES_UNSEEN;
    }
    program->drawing = spisor_program_pages(program, DRAWING, DRAWING_REVISION, refusal);
    if (program->drawing == NULL) {
        return program_has_drawing(program) ? SPISOR_PROGRAM_PAGES_FAILED : SPISOR_PROGRAM_PAGES_UNSEEN;
    }
    int is_shown = open_terminal(program, shown, refusal) && run_terminal(program, shown, &ended, refusal);
    int is_signalled = ended.reason == TERMINAL_REASON_SIGNAL;
    shown->close(shown->context, is_signalled);
    close_terminal(program);
    ending->code = is_signalled ? SIGNAL_CODE + (int)ended.signal : (int)ended.code;
    ending->is_asked = is_shown && ended.reason == TERMINAL_REASON_ASKED;
    return is_shown ? SPISOR_PROGRAM_PAGES_SHOWN : SPISOR_PROGRAM_PAGES_FAILED;
}

void spisor_program_leave_pages(spisor_program *program, int code) {
    if (program->terminal != NULL) {
        program->drawing->leave(program->drawing->context, program->terminal, (uint32_t)code);
    }
}
