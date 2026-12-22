#if !defined(_WIN32)
#define _POSIX_C_SOURCE 200809L
#endif

#include "secret_answers.h"

#include <string.h>

#include "action_inputs.h"
#include "allocation.h"
#include "cache_refusal.h"
#include "catalog_text.h"
#include "host_output.h"
#include "host_service.h"
#include "secret_question.h"
#include "spisor/definition.h"
#include "utf8_text.h"

#define PIPE_FIX                                                                                                     \
    "in a terminal, run the command again and type it when asked; in a script, write it to the command's standard "  \
    "input, a line for each secret in the order the action declares them"
#define LENGTH_FIX "check that the secret alone is given, not a file that holds more"
#define ESCAPE 0x1B
#define TEXT_FIX "give the secret as UTF-8 text without a NUL"
#define BYTE_ORDER_MARK "\xEF\xBB\xBF"

typedef enum input_kind { INPUT_TERMINAL, INPUT_SHOWN_TERMINAL, INPUT_STREAM } input_kind;

#if defined(_WIN32)
#include <windows.h>

#include <wchar.h>

typedef struct pipe_name {
    FILE_NAME_INFO information;
    wchar_t rest[512];
} pipe_name;

/**
 * Whether standard input is the terminal of MSYS or Cygwin, which hands a Windows program a pipe and shows what is
 * typed itself, so nothing here could hide it.
 */
static int is_shown_terminal(HANDLE input) {
    pipe_name name;
    memset(&name, 0, sizeof name);
    if (GetFileType(input) != FILE_TYPE_PIPE ||
        !GetFileInformationByHandleEx(input, FileNameInfo, &name, sizeof name - sizeof(wchar_t))) {
        return 0;
    }
    const wchar_t *text = name.information.FileName;
    return (wcsstr(text, L"msys-") != NULL || wcsstr(text, L"cygwin-") != NULL) && wcsstr(text, L"-pty") != NULL;
}

static input_kind kind_of_input(void) {
    HANDLE input = GetStdHandle(STD_INPUT_HANDLE);
    DWORD mode = 0;
    return GetConsoleMode(input, &mode) ? INPUT_TERMINAL : is_shown_terminal(input) ? INPUT_SHOWN_TERMINAL : INPUT_STREAM;
}

static long read_input(char *buffer, size_t size) {
    DWORD read = 0;
    return ReadFile(GetStdHandle(STD_INPUT_HANDLE), buffer, (DWORD)size, &read, NULL) ? (long)read : 0;
}

#else
#include <errno.h>
#include <unistd.h>

static input_kind kind_of_input(void) {
    return isatty(STDIN_FILENO) ? INPUT_TERMINAL : INPUT_STREAM;
}

static long read_input(char *buffer, size_t size) {
    ssize_t got;
    while ((got = read(STDIN_FILENO, buffer, size)) < 0 && errno == EINTR) {
    }
    return (long)got;
}

#endif

/** The names of the secrets of inputs, joined by commas, freed; NULL when memory runs out. */
static char *names_of(const cJSON *inputs) {
    runtime_catalog_text names;
    runtime_catalog_text_start(&names);
    const cJSON *input;
    cJSON_ArrayForEach(input, inputs) {
        if (runtime_is_secret_input(input) && !(runtime_catalog_text_add(&names, names.length == 0 ? "" : ", ") &&
                                                runtime_catalog_text_add(&names, input->string))) {
            runtime_catalog_text_discard(&names);
            return NULL;
        }
    }
    return runtime_catalog_text_finish(&names);
}

/** The refusal of the parts before the secrets' names, the names, and the part after them. */
static cJSON *refusal_naming(const char *before, const cJSON *inputs, const char *after, const char *fix) {
    char *names = names_of(inputs);
    const char *parts[3] = {before, names, after};
    cJSON *refusal = names == NULL ? NULL : host_refusal_of(parts, 3, fix);
    spisor_memory_release(names);
    return refusal;
}

/** The refusal of the parts before name, one secret, and the part after it. */
static cJSON *refusal_about(const char *before, const char *name, const char *after, const char *fix) {
    const char *parts[3] = {before, name, after};
    return host_refusal_of(parts, 3, fix);
}

static int is_last_secret(const cJSON *input) {
    for (const cJSON *next = input->next; next != NULL; next = next->next) {
        if (runtime_is_secret_input(next)) {
            return 0;
        }
    }
    return 1;
}

static size_t without_line_end(const char *text, size_t length) {
    length -= length > 0 && text[length - 1] == '\n';
    length -= length > 0 && text[length - 1] == '\r';
    return length;
}

/** Adds the length bytes of value under name unless they are blank; 0 when memory runs out. */
static int add_secret(cJSON *secrets, const char *name, const char *value, size_t length) {
    if (length == 0) {
        return 1;
    }
    char *text = spisor_memory_allocate(length + 1);
    if (text == NULL) {
        return 0;
    }
    memcpy(text, value, length);
    text[length] = 0;
    int added = runtime_is_blank(text) || cJSON_AddStringToObject(secrets, name, text) != NULL;
    spisor_overwrite(text, length);
    spisor_memory_release(text);
    return added;
}

/** Whether the length bytes of text are UTF-8 without a NUL; 0 also with *out_of_memory set. */
static int is_text(const char *text, size_t length, int *out_of_memory) {
    char *read = runtime_utf8_text(text, length, 0);
    int same = read != NULL && strlen(read) == length && memcmp(read, text, length) == 0;
    *out_of_memory = read == NULL;
    if (read != NULL) {
        spisor_overwrite(read, strlen(read));
    }
    spisor_memory_release(read);
    return same;
}

/** {name: value} of each secret of inputs in text, which is UTF-8; NULL when memory runs out. */
static cJSON *split(const cJSON *inputs, const char *text, size_t length) {
    cJSON *secrets = cJSON_CreateObject();
    const char *end = text + length;
    int complete = secrets != NULL;
    const cJSON *input;
    cJSON_ArrayForEach(input, inputs) {
        if (!complete || !runtime_is_secret_input(input)) {
            continue;
        }
        const char *line_end = is_last_secret(input) ? NULL : memchr(text, '\n', (size_t)(end - text));
        const char *next = line_end == NULL ? end : line_end + 1;
        complete = add_secret(secrets, input->string, text, without_line_end(text, (size_t)(next - text)));
        text = next;
    }
    if (!complete) {
        cJSON_Delete(secrets);
        return NULL;
    }
    return secrets;
}

/** Refuses the first secret of inputs that secrets lacks and that is not optional; NULL when none is. */
static cJSON *missing_refusal(const cJSON *inputs, const cJSON *secrets, int *out_of_memory) {
    const cJSON *input;
    cJSON_ArrayForEach(input, inputs) {
        if (runtime_is_secret_input(input) && !runtime_is_optional_input(input) &&
            cJSON_GetObjectItemCaseSensitive(secrets, input->string) == NULL) {
            cJSON *refusal = refusal_about("standard input gave nothing for the secret ", input->string, "", PIPE_FIX);
            *out_of_memory = refusal == NULL;
            return refusal;
        }
    }
    return NULL;
}

cJSON *host_secrets_in(const cJSON *inputs, const char *text, size_t length, cJSON **refusal) {
    size_t mark = strlen(BYTE_ORDER_MARK);
    int out_of_memory = 0;
    if (length >= mark && memcmp(text, BYTE_ORDER_MARK, mark) == 0) {
        text += mark;
        length -= mark;
    }
    if (!is_text(text, length, &out_of_memory)) {
        *refusal = out_of_memory ? NULL
                                 : refusal_naming("what standard input gave for the secret ", inputs,
                                                  " is no UTF-8 text", TEXT_FIX);
        return NULL;
    }
    cJSON *secrets = split(inputs, text, length);
    *refusal = secrets == NULL ? NULL : missing_refusal(inputs, secrets, &out_of_memory);
    if (*refusal != NULL || out_of_memory) {
        cJSON_Delete(secrets);
        return NULL;
    }
    return secrets;
}

static cJSON *too_long_refusal(const cJSON *inputs) {
    return refusal_naming("what was given for the secret ", inputs, " is longer than a secret may be", LENGTH_FIX);
}

static cJSON *read_from_stream(const cJSON *inputs, cJSON **refusal) {
    char *names = names_of(inputs);
    char *text = names == NULL ? NULL : spisor_memory_allocate(HOST_LONGEST_SECRET + 1);
    size_t length = 0;
    long got = 1;
    if (text == NULL) {
        spisor_memory_release(names);
        return NULL;
    }
    host_write(1, "reading the secret ");
    host_write(1, names);
    host_write(1, " from standard input\n");
    while (got > 0 && length <= HOST_LONGEST_SECRET) {
        got = read_input(text + length, HOST_LONGEST_SECRET + 1 - length);
        length += got > 0 ? (size_t)got : 0;
    }
    cJSON *secrets = NULL;
    if (length > HOST_LONGEST_SECRET) {
        *refusal = too_long_refusal(inputs);
    } else {
        secrets = host_secrets_in(inputs, text, length, refusal);
    }
    spisor_overwrite(text, HOST_LONGEST_SECRET + 1);
    spisor_memory_release(text);
    spisor_memory_release(names);
    return secrets;
}

/** `<label or name> (not shown as you type): `, its control characters visible, freed; NULL when memory runs out. */
static char *question_for(const cJSON *input) {
    const char *label = host_text(input, "label");
    const char *parts[2] = {label == NULL ? input->string : label, " (not shown as you type): "};
    char *question = runtime_cache_text(parts, 2);
    char *printable = question == NULL ? NULL : host_printable(question);
    spisor_memory_release(question);
    return printable;
}

/** Why the terminal gave no secret name; NULL when memory runs out, which outcome may be too. */
static cJSON *unanswered_refusal(const char *name, host_secret_outcome outcome) {
    switch (outcome) {
    case HOST_SECRET_NO_TERMINAL:
        return refusal_about("there is no terminal to ask for the secret ", name, " on", PIPE_FIX);
    case HOST_SECRET_ENDED:
        return refusal_about("the question ended before the secret ", name, " was given", PIPE_FIX);
    case HOST_SECRET_SEVERAL_LINES:
        return refusal_about("more than one line was given for the secret ", name, ", so none of it was taken",
                             "run the command again and paste the secret alone; one of several lines is written to the "
                             "command's standard input instead");
    case HOST_SECRET_TOO_LONG:
        return refusal_about("what was given for the secret ", name, " is longer than a secret may be", LENGTH_FIX);
    case HOST_SECRET_NOT_TEXT:
        return refusal_about("what was typed for the secret ", name, " holds more than text",
                             "type or paste the secret alone, without arrow keys, or write it to the command's "
                             "standard input");
    default:
        return NULL;
    }
}

/** NOT_TEXT for an answer that is no UTF-8 or holds an escape, as the marks of a bracketed paste do, else outcome. */
static host_secret_outcome checked(host_secret_outcome outcome, const char *answer) {
    int out_of_memory = 0;
    if (outcome == HOST_SECRET_GIVEN && strchr(answer, ESCAPE) != NULL) {
        return HOST_SECRET_NOT_TEXT;
    }
    if (outcome != HOST_SECRET_GIVEN || is_text(answer, strlen(answer), &out_of_memory)) {
        return outcome;
    }
    return out_of_memory ? HOST_SECRET_OUT_OF_MEMORY : HOST_SECRET_NOT_TEXT;
}

/** Asks for one secret and adds it to secrets; 0 with *refusal set, or with it NULL when memory runs out. */
static int ask_for(const cJSON *input, cJSON *secrets, cJSON **refusal) {
    host_terminal terminal = host_controlling_terminal();
    char *question = question_for(input);
    char *answer = NULL;
    host_secret_outcome outcome =
        question == NULL ? HOST_SECRET_OUT_OF_MEMORY
                         : host_ask_secret(question, &terminal, runtime_is_optional_input(input), &answer);
    outcome = checked(outcome, answer);
    int added = outcome == HOST_SECRET_GIVEN && add_secret(secrets, input->string, answer, strlen(answer));
    if (answer != NULL) {
        spisor_overwrite(answer, strlen(answer));
    }
    spisor_memory_release(answer);
    spisor_memory_release(question);
    *refusal = unanswered_refusal(input->string, outcome);
    return added;
}

static cJSON *read_from_terminal(const cJSON *inputs, cJSON **refusal) {
    cJSON *secrets = cJSON_CreateObject();
    const cJSON *input;
    cJSON_ArrayForEach(input, inputs) {
        if (runtime_is_secret_input(input) && (secrets == NULL || !ask_for(input, secrets, refusal))) {
            cJSON_Delete(secrets);
            return NULL;
        }
    }
    return secrets;
}

cJSON *host_read_secrets(const cJSON *inputs, cJSON **refusal) {
    input_kind kind = kind_of_input();
    *refusal = NULL;
    if (kind == INPUT_SHOWN_TERMINAL) {
        *refusal = refusal_naming("this terminal would show the secret ", inputs, " as it is typed",
                                  "run the command in Windows Terminal, PowerShell or cmd, or through winpty, or write "
                                  "the secret to its standard input from a script");
        return NULL;
    }
    return kind == INPUT_TERMINAL ? read_from_terminal(inputs, refusal) : read_from_stream(inputs, refusal);
}
