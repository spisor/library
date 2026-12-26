#include "cli/npm_shim.h"

#include <ctype.h>
#include <string.h>

#include "allocation.h"
#include "host_rules.h"
#include "on_path.h"
#include "process_environment.h"
#include "text_builder.h"
#include "spisor/file.h"
#include "cli/windows_command.h"

#define SHIM_HEAD                                                                                     \
    "@ECHO off\nGOTO start\n:find_dp0\nSET dp0=%~dp0\nEXIT /b\n:start\nSETLOCAL\nCALL :find_dp0\n"
#define SHIM_FOLDER "\"%dp0%\\"
#define INTERPRETER_BESIDE "\nIF EXIST " SHIM_FOLDER
#define INTERPRETER_ON_PATH "\"\n) ELSE (\n  SET \"_prog="
#define INTERPRETER_START                                                     \
    "\n  SET PATHEXT=%PATHEXT:;.JS;=;%\n)\n\nendLocal & goto #_undefined_# 2>NUL || title %COMSPEC% & \"%_prog%\""
/** What a batch file would expand or act on, so no text holding one is taken as it stands. */
#define BATCH_CHARACTERS "%!^&|<>()\"\r\n"

static int add_text(cJSON *array, const char *text) {
    return cJSON_AddItemToArray(array, cJSON_CreateString(text));
}

static int take(const char **at, const char *expected) {
    size_t length = strlen(expected);
    if (strncmp(*at, expected, length) != 0) {
        return 0;
    }
    *at += length;
    return 1;
}

static void pass_spaces(const char **at) {
    while (**at == ' ') {
        ++*at;
    }
}

/** The text up to end, freed, *at moved past end; NULL when no plain text ends there, or with *out_of_memory set. */
static char *take_until(const char **at, char end, int *out_of_memory) {
    size_t length = strcspn(*at, BATCH_CHARACTERS);
    if (end == ' ') {
        size_t word = strcspn(*at, " ");
        length = word < length ? word : length;
    }
    if (length == 0 || (*at)[length] != end) {
        return NULL;
    }
    char *text = spisor_memory_allocate(length + 1);
    *out_of_memory = text == NULL;
    if (text != NULL) {
        memcpy(text, *at, length);
        text[length] = 0;
        *at += length + 1;
    }
    return text;
}

/** Whether name is cmd, in any case, which reads its command line by rules of its own. */
static int is_command_shell(const char *name) {
    return strlen(name) == 3 && tolower((unsigned char)name[0]) == 'c' && tolower((unsigned char)name[1]) == 'm' &&
           tolower((unsigned char)name[2]) == 'd';
}

/** `node.exe`, twice, then `node`, as the shim names the interpreter beside it and then the one on the PATH. */
static int take_interpreter(const char **at, cli_npm_shim *shim, int *out_of_memory) {
    char *beside = take(at, INTERPRETER_BESIDE) ? take_until(at, '"', out_of_memory) : NULL;
    int named = beside != NULL && take(at, " (\n  SET \"_prog=%dp0%\\") && take(at, beside) && take(at, INTERPRETER_ON_PATH);
    shim->interpreter = named ? take_until(at, '"', out_of_memory) : NULL;
    size_t length = shim->interpreter == NULL ? 0 : strlen(shim->interpreter);
    named = shim->interpreter != NULL && !is_command_shell(shim->interpreter) &&
            strncmp(beside, shim->interpreter, length) == 0 &&
            strcmp(beside + length, ".exe") == 0 && strpbrk(shim->interpreter, "\\/:") == NULL;
    spisor_memory_release(beside);
    return named && take(at, INTERPRETER_START);
}

static int take_options(const char **at, cli_npm_shim *shim, int *out_of_memory) {
    for (pass_spaces(at); **at != '"'; pass_spaces(at)) {
        char *option = take_until(at, ' ', out_of_memory);
        if (option == NULL) {
            return 0;
        }
        *out_of_memory = !add_text(shim->options, option);
        spisor_memory_release(option);
        if (*out_of_memory) {
            return 0;
        }
    }
    return 1;
}

/** The target, every argument passed on, and nothing but line ends after them. */
static int take_target(const char **at, cli_npm_shim *shim, int *out_of_memory) {
    shim->target = take(at, SHIM_FOLDER) ? take_until(at, '"', out_of_memory) : NULL;
    pass_spaces(at);
    return shim->target != NULL && take(at, "%*") && (*at)[strspn(*at, "\n")] == 0;
}

static char *without_carriage_returns(const char *text) {
    char *plain = spisor_memory_allocate(strlen(text) + 1);
    size_t used = 0;
    for (; plain != NULL && *text != 0; text++) {
        if (*text != '\r') {
            plain[used++] = *text;
        }
    }
    if (plain != NULL) {
        plain[used] = 0;
    }
    return plain;
}

int cli_read_npm_shim(const char *text, cli_npm_shim *shim, int *out_of_memory) {
    char *plain = without_carriage_returns(text);
    memset(shim, 0, sizeof *shim);
    shim->options = cJSON_CreateArray();
    *out_of_memory = plain == NULL || shim->options == NULL;
    const char *at = plain;
    int read = !*out_of_memory && take(&at, SHIM_HEAD) &&
               (*at == '"' || (take_interpreter(&at, shim, out_of_memory) && take_options(&at, shim, out_of_memory))) &&
               take_target(&at, shim, out_of_memory);
    spisor_memory_release(plain);
    if (!read) {
        cli_free_npm_shim(shim);
    }
    return read;
}

void cli_free_npm_shim(cli_npm_shim *shim) {
    spisor_memory_release(shim->interpreter);
    spisor_memory_release(shim->target);
    cJSON_Delete(shim->options);
    memset(shim, 0, sizeof *shim);
}

/** The text of the file at path, freed; NULL when it cannot be read, or with *out_of_memory set. */
static char *text_of_file(const char *path, int *out_of_memory) {
    size_t length = 0;
    spisor_read_outcome outcome = SPISOR_READ_FAILED;
    char *text = (char *)spisor_read_file_reporting(path, &length, &outcome);
    *out_of_memory = outcome == SPISOR_READ_OUT_OF_MEMORY;
    return text;
}

/** The file name names in the folder batch lies in, freed; NULL when memory runs out. */
static char *beside(const char *batch, const char *name) {
    const char *segments[3] = {batch, "..", name};
    return spisor_path_join(SPISOR_HOST_IS_WINDOWS, segments, 3);
}

/** Where name stands on the PATH of environment, freed; NULL when it does not, or with *out_of_memory set. */
static char *found_on_path(const char *name, const cJSON *environment, int *out_of_memory) {
    cJSON *own = environment == NULL ? spisor_process_environment() : NULL;
    const cJSON *searched = environment == NULL ? own : environment;
    char *found = NULL;
    *out_of_memory =
        searched == NULL || spisor_find_on_path(1, name, searched, &found) == SPISOR_ON_PATH_OUT_OF_MEMORY;
    cJSON_Delete(own);
    return found;
}

/** The program running the shim's target, freed; NULL when there is none, or with *out_of_memory set. */
static char *interpreter_of(const char *batch, const cli_npm_shim *shim, const cJSON *environment, int *out_of_memory) {
    const char *parts[2] = {shim->interpreter, ".exe"};
    char *name = spisor_joined_text(parts, 2);
    char *path = name == NULL ? NULL : beside(batch, name);
    spisor_file_presence found = path == NULL ? SPISOR_FILE_OUT_OF_MEMORY : spisor_probe_file(path);
    *out_of_memory = found == SPISOR_FILE_OUT_OF_MEMORY;
    spisor_memory_release(name);
    if (found == SPISOR_FILE_PRESENT) {
        return path;
    }
    spisor_memory_release(path);
    return *out_of_memory ? NULL : found_on_path(shim->interpreter, environment, out_of_memory);
}

static int add_texts(cJSON *array, const cJSON *texts) {
    const cJSON *text;
    cJSON_ArrayForEach(text, texts) {
        if (!add_text(array, text->valuestring)) {
            return 0;
        }
    }
    return 1;
}

/** {executable, arguments}, target handed to interpreter after the shim's options, or started itself; NULL out of memory. */
static cJSON *start_of(const cli_npm_shim *shim, const char *interpreter, const char *target, const cJSON *arguments) {
    cJSON *start = cJSON_CreateObject();
    cJSON *list = start == NULL ? NULL : cJSON_AddArrayToObject(start, "arguments");
    const char *executable = interpreter == NULL ? target : interpreter;
    int built = list != NULL && cJSON_AddStringToObject(start, "executable", executable) != NULL &&
                add_texts(list, shim->options) && (interpreter == NULL || add_text(list, target)) &&
                add_texts(list, arguments);
    if (!built) {
        cJSON_Delete(start);
        return NULL;
    }
    return start;
}

static cJSON *start_named_by(const char *batch, const cli_npm_shim *shim, const cJSON *arguments,
                             const cJSON *environment, int *out_of_memory) {
    char *target = beside(batch, shim->target);
    char *interpreter = NULL;
    cJSON *start = NULL;
    *out_of_memory = target == NULL;
    if (target != NULL && shim->interpreter != NULL) {
        interpreter = interpreter_of(batch, shim, environment, out_of_memory);
    }
    const char *executable = shim->interpreter == NULL ? target : interpreter;
    if (!*out_of_memory && executable != NULL && !cli_needs_command_shell(executable)) {
        start = start_of(shim, interpreter, target, arguments);
        *out_of_memory = start == NULL;
    }
    spisor_memory_release(interpreter);
    spisor_memory_release(target);
    return start;
}

cJSON *cli_npm_shim_start(const char *batch, const cJSON *arguments, const cJSON *environment, int *out_of_memory) {
    cli_npm_shim shim;
    char *text = text_of_file(batch, out_of_memory);
    int read = text != NULL && cli_read_npm_shim(text, &shim, out_of_memory);
    cJSON *start = read ? start_named_by(batch, &shim, arguments, environment, out_of_memory) : NULL;
    if (read) {
        cli_free_npm_shim(&shim);
    }
    spisor_memory_release(text);
    return start;
}
