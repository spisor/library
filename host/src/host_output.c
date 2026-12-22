#include "host_output.h"
#include "allocation.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "sendable_text.h"
#include "spisor/json_write.h"

#if defined(_WIN32)
#include <windows.h>
#endif

#define USAGE                                                                                                         \
    "usage: spisor-host [--refused-exit <code>] <command>\n"                                                                                                        \
    "  spisor-host install --catalog <path or url> [--plugin <id>]... [--application <id>=<method|skip>]... "        \
    "[--take-command <name>]...\n"                                                                                    \
    "  spisor-host install --name <[marketplace/]name> --application <id> [--accept <id>] [--accept-rewrite <commit>] "\
    "[--accept-number <account>=<number>,...] [--accept-at <place>,...]\n"                                                                                     \
    "  spisor-host status\n"                                                                                          \
    "  spisor-host update\n"                                                                                          \
    "  spisor-host remove <host-id>\n"                                                                                \
    "  spisor-host open <loader-id> [-- arguments for the application | words]...\n"                                  \
    "  spisor-host launch <loader-id> [arguments for the application]...\n"                                           \
    "  spisor-host session <loader-id> --for <process id>\n"                                                          \
    "  spisor-host action <host-id> <plugin> <action> [--input <name>=<value>]... [--allow <address>]\n"              \
    "    (a secret is never given as --input: it is asked for, or read from standard input when that is no terminal)\n" \
    "  spisor-host background <host-id>\n"                                                                            \
    "  spisor-host ui [<loader-id>] [--window]\n"                                                                     \
    "  spisor-host hook <loader-id> <event> [<member>]\n"                                                                        \
    "  spisor-host catalog build [--plugin <directory>]... [--host <directory>[@<platform>]]... "                     \
    "[--library <id>=<directory>@<platform>]... --out <directory>\n"                                                  \
    "  spisor-host marketplace build --list <path> --out <path> [--token-env <variable> --token-host <host>]\n"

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

void host_write(int to_error, const char *text) {
    FILE *stream = to_error ? stderr : stdout;
    fflush(stream);
    if (!written_to_console(GetStdHandle(to_error ? STD_ERROR_HANDLE : STD_OUTPUT_HANDLE), text)) {
        fwrite(text, 1, strlen(text), stream);
        fflush(stream);
    }
}

#else

void host_write(int to_error, const char *text) {
    FILE *stream = to_error ? stderr : stdout;
    fwrite(text, 1, strlen(text), stream);
    fflush(stream);
}

#endif

void host_print_json(const cJSON *value) {
    char *text = spisor_json_stringify_for_terminal(value);
    if (text != NULL) {
        host_write(0, text);
        host_write(0, "\n");
    }
    spisor_memory_release(text);
}


char *host_printable(const char *text) {
    size_t length = strlen(text);
    char *escaped = spisor_memory_allocate(length * 6 + 1);
    size_t used = 0;
    for (size_t index = 0; escaped != NULL && index < length; index++) {
        unsigned char byte = (unsigned char)text[index];
        if (runtime_begins_with_unseen(text + index)) {
            int is_long = byte == 0xE2;
            unsigned second = (unsigned char)text[index + 1] & 0x3Fu;
            unsigned point = is_long ? 0x2000u | second << 6 | ((unsigned char)text[index + 2] & 0x3Fu)
                                     : (byte & 0x1Fu) << 6 | second;
            used += (size_t)snprintf(escaped + used, 7, "\\u%04x", point);
            index += is_long ? 2 : 1;
        } else if (byte < 0x20 || byte == 0x7F) {
            used += (size_t)snprintf(escaped + used, 5, "\\x%02x", (unsigned)byte);
        } else {
            escaped[used++] = (char)byte;
        }
    }
    if (escaped != NULL) {
        escaped[used] = 0;
    }
    return escaped;
}

void host_print_refusal(const cJSON *refusal) {
    const cJSON *message = cJSON_GetObjectItemCaseSensitive(refusal, "message");
    const cJSON *fix = cJSON_GetObjectItemCaseSensitive(refusal, "fix");
    host_write(1, cJSON_IsString(message) ? message->valuestring : "spisor-host ran out of memory");
    host_write(1, "\nfix: ");
    host_write(1, cJSON_IsString(fix) ? fix->valuestring : "close other programs, then run the command again");
    host_write(1, "\n");
}

void host_print_refusal_printably(const cJSON *refusal) {
    const cJSON *message = cJSON_GetObjectItemCaseSensitive(refusal, "message");
    const cJSON *fix = cJSON_GetObjectItemCaseSensitive(refusal, "fix");
    char *safe_message = cJSON_IsString(message) ? host_printable(message->valuestring) : NULL;
    char *safe_fix = cJSON_IsString(fix) ? host_printable(fix->valuestring) : NULL;
    host_write(1, safe_message == NULL ? "spisor-host ran out of memory" : safe_message);
    host_write(1, "\nfix: ");
    host_write(1, safe_fix == NULL ? "close other programs, then run the command again" : safe_fix);
    host_write(1, "\n");
    spisor_memory_release(safe_fix);
    spisor_memory_release(safe_message);
}

static int refused_exit = HOST_EXIT_REFUSED;

int host_take_refused_exit(int count, char **arguments) {
    if (count < 1 || strcmp(arguments[0], "--refused-exit") != 0) {
        return 0;
    }
    char *end = NULL;
    long code = count < 2 ? 0 : strtol(arguments[1], &end, 10);
    if (count < 2 || end == arguments[1] || *end != 0 || code < 1 || code > 255) {
        return -1;
    }
    refused_exit = (int)code;
    return 2;
}

int host_refuse_printably(cJSON *refusal) {
    host_print_refusal_printably(refusal);
    cJSON_Delete(refusal);
    return refused_exit;
}

int host_refuse(cJSON *refusal) {
    host_print_refusal(refusal);
    cJSON_Delete(refusal);
    return refused_exit;
}

int host_misuse(const char *message) {
    host_write(1, message);
    host_write(1, "\n" USAGE);
    return HOST_EXIT_MISUSED;
}
