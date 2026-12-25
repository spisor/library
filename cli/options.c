#include "cli/options.h"

#include <stdlib.h>
#include <string.h>

#include "allocation.h"
#include "text_builder.h"

static char *problem_of(const char *first, const char *second) {
    const char *parts[2] = {first, second};
    return spisor_joined_text(parts, 2);
}

/** The problem of an option not taken, argument's first name_length bytes, without the value after them. */
static char *problem_naming(const char *argument, size_t name_length) {
    char *name = spisor_copy_bytes(argument, name_length);
    char *problem = name == NULL ? NULL : problem_of("unknown option ", name);
    spisor_memory_release(name);
    return problem;
}

/** The option arguments names, ignoring an =value part; NULL for an option this command does not take. */
static cli_option *option_named(const char *argument, cli_option *options, size_t option_count, size_t *name_length) {
    const char *equals = strchr(argument, '=');
    *name_length = equals == NULL ? strlen(argument) : (size_t)(equals - argument);
    for (size_t index = 0; index < option_count; index++) {
        if (strlen(options[index].name) == *name_length && strncmp(argument, options[index].name, *name_length) == 0) {
            return &options[index];
        }
    }
    return NULL;
}

static int add_value(cli_option *option, const char *value) {
    if (option->values == NULL) {
        option->values = cJSON_CreateArray();
    }
    cJSON *text = option->values == NULL ? NULL : cJSON_CreateString(value);
    if (text == NULL || !cJSON_AddItemToArray(option->values, text)) {
        cJSON_Delete(text);
        return 0;
    }
    return 1;
}

static int add_positional(cJSON *positionals, const char *argument, char **problem) {
    if (positionals == NULL) {
        *problem = spisor_copy_text("one argument too many");
        return 0;
    }
    return cJSON_AddItemToArray(positionals, cJSON_CreateString(argument));
}

int cli_parse_options(int count, char **arguments, cli_option *options, size_t option_count, cJSON *positionals,
                       char **problem) {
    *problem = NULL;
    int options_ended = 0;
    for (int index = 0; index < count; index++) {
        const char *argument = arguments[index];
        if (!options_ended && strcmp(argument, CLI_END_OF_OPTIONS) == 0) {
            options_ended = 1;
            continue;
        }
        if (options_ended || strncmp(argument, "--", 2) != 0) {
            if (!add_positional(positionals, argument, problem)) {
                return 0;
            }
            continue;
        }
        size_t name_length = 0;
        cli_option *option = option_named(argument + 2, options, option_count, &name_length);
        if (option == NULL) {
            *problem = problem_naming(argument, 2 + name_length);
            return 0;
        }
        const char *value = argument[2 + name_length] == '=' ? argument + 3 + name_length : NULL;
        if (value == NULL && (index + 1 >= count || strncmp(arguments[index + 1], "--", 2) == 0)) {
            *problem = problem_of(argument, " needs a value");
            return 0;
        }
        if (!add_value(option, value != NULL ? value : arguments[++index])) {
            return 0;
        }
    }
    return 1;
}

void cli_free_options(cli_option *options, size_t option_count) {
    for (size_t index = 0; index < option_count; index++) {
        cJSON_Delete(options[index].values);
        options[index].values = NULL;
    }
}

const char *cli_last_value(const cli_option *option) {
    int size = cJSON_GetArraySize(option->values);
    const cJSON *last = size == 0 ? NULL : cJSON_GetArrayItem(option->values, size - 1);
    return cJSON_IsString(last) ? last->valuestring : NULL;
}
