#include "cli/output.h"

#include <stdio.h>
#include <string.h>

#include "allocation.h"
#include "spisor/json_write.h"
#include "text_builder.h"
#include "visible_text.h"

#if defined(_WIN32)
#include <windows.h>
#endif

#define OUT_OF_MEMORY_FIX "close other programs, then run the command again"

static const cli_program UNNAMED = {"the program", NULL, NULL};
static const cli_program *speaker = &UNNAMED;

void cli_speak_for(const cli_program *program) {
    speaker = program;
}

const cli_program *cli_speaker(void) {
    return speaker;
}

#if defined(_WIN32)

static int written_to_console(HANDLE stream, const char *text) {
    DWORD mode = 0;
    if (!GetConsoleMode(stream, &mode)) {
        return 0;
    }
    int units = MultiByteToWideChar(CP_UTF8, 0, text, -1, NULL, 0);
    wchar_t *wide = units <= 0 ? NULL : spisor_memory_allocate((size_t)units * sizeof *wide);
    int written = wide != NULL && MultiByteToWideChar(CP_UTF8, 0, text, -1, wide, units) == units &&
                  WriteConsoleW(stream, wide, (DWORD)(units - 1), NULL, NULL);
    spisor_memory_release(wide);
    return written;
}

void cli_write(int to_error, const char *text) {
    FILE *stream = to_error ? stderr : stdout;
    fflush(stream);
    if (!written_to_console(GetStdHandle(to_error ? STD_ERROR_HANDLE : STD_OUTPUT_HANDLE), text)) {
        fwrite(text, 1, strlen(text), stream);
        fflush(stream);
    }
}

#else

void cli_write(int to_error, const char *text) {
    FILE *stream = to_error ? stderr : stdout;
    fwrite(text, 1, strlen(text), stream);
    fflush(stream);
}

#endif

void cli_print_json(const cJSON *value) {
    char *text = value == NULL ? NULL : spisor_json_stringify_for_terminal(value);
    if (text != NULL) {
        cli_write(0, text);
        cli_write(0, "\n");
    }
    spisor_memory_release(text);
}

char *cli_printable(const char *text) {
    return spisor_visible_text(text);
}

/** The text member name of refusal as it is printed, freed; NULL for none and when memory runs out. */
static char *shown_member(const cJSON *refusal, const char *name, char *(*shown)(const char *text)) {
    const cJSON *member = cJSON_GetObjectItemCaseSensitive(refusal, name);
    return !cJSON_IsString(member) ? NULL
           : shown == NULL         ? spisor_copy_text(member->valuestring)
                                   : shown(member->valuestring);
}

static void write_refusal(const char *message, const char *fix) {
    if (message == NULL) {
        cli_write(1, speaker->name);
        cli_write(1, " ran out of memory");
    } else {
        cli_write(1, message);
    }
    cli_write(1, "\nfix: ");
    cli_write(1, fix == NULL ? OUT_OF_MEMORY_FIX : fix);
    cli_write(1, "\n");
}

void cli_print_refusal(const cJSON *refusal) {
    const cJSON *message = cJSON_GetObjectItemCaseSensitive(refusal, "message");
    char *fix = shown_member(refusal, "fix", speaker->shown_fix);
    write_refusal(cJSON_IsString(message) ? message->valuestring : NULL, fix);
    spisor_memory_release(fix);
}

void cli_print_refusal_printably(const cJSON *refusal) {
    char *message = shown_member(refusal, "message", cli_printable);
    char *fix = shown_member(refusal, "fix", speaker->shown_fix);
    char *safe_fix = fix == NULL ? NULL : cli_printable(fix);
    write_refusal(message, safe_fix);
    spisor_memory_release(safe_fix);
    spisor_memory_release(fix);
    spisor_memory_release(message);
}

int cli_refuse_printably(cJSON *refusal) {
    cli_print_refusal_printably(refusal);
    cJSON_Delete(refusal);
    return CLI_EXIT_REFUSED;
}

int cli_refuse(cJSON *refusal) {
    cli_print_refusal(refusal);
    cJSON_Delete(refusal);
    return CLI_EXIT_REFUSED;
}
