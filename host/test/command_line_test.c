#include "install_fixture.h"
#include "spisor/allocation.h"

#include "absent_applications.h"
#include "application_choices.h"
#include "offered_hosts.h"
#include "cli/options.h"
#include "npm_shim.h"
#include "cli/terminal_question.h"
#include "cli/windows_command.h"

static char scratch[1024];

static char *scratch_file(const char *name, const char *content) {
    char *path = runtime_joined(scratch, name);
    if (content != NULL) {
        write_file(path, content);
    }
    return path;
}

static void writes_the_question_to_the_terminal_and_answers_the_first_line_typed(void) {
    char *input = scratch_file("in", "2\nignored\n");
    char *output = scratch_file("out", "");
    cli_terminal terminal = {input, output};
    char *answer = cli_ask_on_terminal("Choose: ", &terminal);
    check_text(answer, "2", "first line");
    char *written = text_in(output, "");
    check_text(written, "Choose: ", "question written");
    spisor_memory_release(written);
    spisor_memory_release(answer);
    spisor_memory_release(output);
    spisor_memory_release(input);
}

static void answers_none_when_the_terminal_ends_before_a_line_is_typed(void) {
    char *input = scratch_file("empty-in", "");
    char *output = scratch_file("empty-out", "");
    cli_terminal terminal = {input, output};
    char *answer = cli_ask_on_terminal("Choose: ", &terminal);
    CHECK(answer == NULL);
    spisor_memory_release(answer);
    spisor_memory_release(output);
    spisor_memory_release(input);
}

static void answers_none_when_there_is_no_terminal_to_open(void) {
    char *input = scratch_file("no/such/in", NULL);
    char *output = scratch_file("no/such/out", NULL);
    cli_terminal terminal = {input, output};
    char *answer = cli_ask_on_terminal("Choose: ", &terminal);
    CHECK(answer == NULL);
    spisor_memory_release(output);
    spisor_memory_release(input);
}

static void names_the_controlling_terminal_of_this_operating_system(void) {
    cli_terminal terminal = cli_controlling_terminal();
#if defined(_WIN32)
    check_text(terminal.input, "\\\\.\\CONIN$", "windows input");
    check_text(terminal.output, "\\\\.\\CONOUT$", "windows output");
#else
    check_text(terminal.input, "/dev/tty", "posix input");
    check_text(terminal.output, "/dev/tty", "posix output");
#endif
}

typedef struct scripted_answers {
    const char *const *answers;
    int asked;
    char questions[4096];
} scripted_answers;

static char *scripted(const char *question, void *context) {
    scripted_answers *script = context;
    strncat(script->questions, question, sizeof script->questions - strlen(script->questions) - 1);
    const char *answer = script->answers[script->asked];
    if (answer == NULL) {
        return NULL;
    }
    script->asked++;
    char *copy = spisor_memory_allocate(strlen(answer) + 1);
    strcpy(copy, answer);
    return copy;
}

static cJSON *choose(const char *missing_json, const char *const *answers, scripted_answers *script) {
    memset(script, 0, sizeof *script);
    script->answers = answers;
    cJSON *missing = parsed(missing_json);
    cJSON *choices = host_choose_methods(missing, scripted, script);
    cJSON_Delete(missing);
    return choices;
}

static void numbers_the_offered_methods_and_skip_and_installs_the_one_chosen_by_number(void) {
    const char *answers[] = {"1", NULL};
    scripted_answers script;
    cJSON *choices = choose("[{\"application\":\"claude\",\"methods\":[\"fake\",\"npm\"]}]", answers, &script);
    expect_json(choices, "{\"claude\":\"fake\"}", "chosen by number");
    check_text(script.questions,
               "claude is not installed and was not found. Install it through:\n  1) fake\n  2) npm\n  3) skip\nChoose 1-3: ",
               "numbered question");
    cJSON_Delete(choices);
}

static void skips_for_skip_typed_by_name_or_number_or_an_empty_answer(void) {
    const char *by_name[] = {"Skip", NULL};
    const char *by_number[] = {"2", NULL};
    const char *empty[] = {"", NULL};
    const char *const *cases[] = {by_name, by_number, empty};
    for (size_t index = 0; index < 3; index++) {
        scripted_answers script;
        cJSON *choices = choose("[{\"application\":\"claude\",\"methods\":[\"fake\"]}]", cases[index], &script);
        expect_json(choices, "{\"claude\":\"skip\"}", "skipped");
        cJSON_Delete(choices);
    }
}

static void picks_a_method_typed_by_name_and_skips_after_three_answers_that_name_none(void) {
    const char *by_name[] = {"fake", NULL};
    scripted_answers script;
    cJSON *named = choose("[{\"application\":\"claude\",\"methods\":[\"fake\"]}]", by_name, &script);
    expect_json(named, "{\"claude\":\"fake\"}", "by name");
    cJSON_Delete(named);
    const char *wrong[] = {"9", "brew", "x", "fake", NULL};
    cJSON *gave_up = choose("[{\"application\":\"claude\",\"methods\":[\"fake\"]}]", wrong, &script);
    expect_json(gave_up, "{\"claude\":\"skip\"}", "three wrong answers");
    CHECK(script.asked == 3);
    cJSON_Delete(gave_up);
}

static void asks_about_no_further_application_once_the_terminal_answers_nothing(void) {
    const char *none[] = {NULL};
    scripted_answers script;
    cJSON *choices = choose("[{\"application\":\"claude\",\"methods\":[\"fake\"]},{\"application\":\"opencode\",\"methods\":[\"fake\"]}]",
                            none, &script);
    expect_json(choices, "{}", "nothing chosen");
    CHECK(strstr(script.questions, "opencode") == NULL);
    cJSON_Delete(choices);
}

static cJSON *choose_offered(const char *offered_json, const char *const *answers, scripted_answers *script) {
    memset(script, 0, sizeof *script);
    script->answers = answers;
    cJSON *offered = parsed(offered_json);
    cJSON *chosen = host_choose_hosts(offered, scripted, script);
    cJSON_Delete(offered);
    return chosen;
}

static void asks_for_each_offered_host_by_its_label_and_takes_only_a_yes(void) {
    static const char OFFERED[] = "[{\"id\":\"quill-loader\",\"label\":\"Quill\"},{\"id\":\"ink-loader\","
                                  "\"label\":\"Ink\\u001b[2J\"},{\"id\":\"brush-loader\",\"label\":\"Brush\"}]";
    const char *answers[] = {"y", "", "yes", NULL};
    scripted_answers script;
    cJSON *chosen = choose_offered(OFFERED, answers, &script);
    expect_json(chosen, "[\"quill-loader\",\"brush-loader\"]", "the hosts answered with yes");
    check_text(script.questions,
               "Quill: install it? [y/N] Ink\\x1b[2J: install it? [y/N] Brush: install it? [y/N] ", "the questions");
    cJSON_Delete(chosen);
}

static void asks_for_no_further_host_once_the_terminal_answers_nothing(void) {
    const char *none[] = {NULL};
    scripted_answers script;
    cJSON *chosen = choose_offered("[{\"id\":\"quill-loader\",\"label\":\"Quill\"},{\"id\":\"ink-loader\","
                                   "\"label\":\"Ink\"}]",
                                   none, &script);
    expect_json(chosen, "[]", "no host");
    CHECK(strstr(script.questions, "Ink") == NULL);
    cJSON_Delete(chosen);
}

static void runs_a_batch_file_through_the_command_shell_with_each_argument_escaped_for_both_parses(void) {
    cJSON *arguments = parsed("[\"a b\",\"x&y\"]");
    char *line = cli_command_shell_line("C:\\bin\\app.cmd", arguments);
    check_text(line, "\"C:\\bin\\app.cmd ^^^\"a^^^ b^^^\" ^^^\"x^^^&y^^^\"\"", "shell line");
    spisor_memory_release(line);
    cJSON_Delete(arguments);
    CHECK(cli_needs_command_shell("C:\\bin\\app.cmd") && cli_needs_command_shell("C:\\bin\\app.BAT") &&
          cli_needs_command_shell("C:\\bin\\app") && !cli_needs_command_shell("C:\\bin\\app.EXE") &&
          !cli_needs_command_shell("C:\\bin\\app.com"));
}

static void escapes_a_quote_and_a_trailing_backslash_as_cross_spawn_does(void) {
    cJSON *arguments = parsed("[\"say \\\"hi\\\"\",\"back\\\\slash\\\\\"]");
    char *line = cli_command_shell_line("app.cmd", arguments);
    check_text(line, "\"app.cmd ^^^\"say^^^ \\^^^\"hi\\^^^\"^^^\" ^^^\"back\\slash\\\\^^^\"\"", "quote and backslash");
    spisor_memory_release(line);
    cJSON_Delete(arguments);
}

static void doubles_a_run_of_backslashes_before_a_quote_and_at_the_end(void) {
    cJSON *ending = parsed("[\"a\\\\\\\\\"]");
    char *ending_line = cli_command_shell_line("x.cmd", ending);
    check_text(ending_line, "\"x.cmd ^^^\"a\\\\\\\\^^^\"\"", "a run at the end");
    cJSON *quoting = parsed("[\"\\\\\\\\\\\"\"]");
    char *quoting_line = cli_command_shell_line("x.cmd", quoting);
    check_text(quoting_line, "\"x.cmd ^^^\"\\\\\\\\\\^^^\"^^^\"\"", "a run before a quote");
    spisor_memory_release(quoting_line);
    cJSON_Delete(quoting);
    spisor_memory_release(ending_line);
    cJSON_Delete(ending);
}

#define SHIM_HEAD                                                                                                     \
    "@ECHO off\r\nGOTO start\r\n:find_dp0\r\nSET dp0=%~dp0\r\nEXIT /b\r\n:start\r\nSETLOCAL\r\nCALL :find_dp0\r\n"
#define SHIM_CHOICE(beside, on_path)                                                                                  \
    "\r\nIF EXIST \"%dp0%\\" beside "\" (\r\n  SET \"_prog=%dp0%\\" beside "\"\r\n) ELSE (\r\n  SET \"_prog=" on_path      \
    "\"\r\n  SET PATHEXT=%PATHEXT:;.JS;=;%\r\n)\r\n\r\n"
#define SHIM_START "endLocal & goto #_undefined_# 2>NUL || title %COMSPEC% & \"%_prog%\" "
#define SHIM_TARGET "\"%dp0%\\node_modules\\npm\\bin\\npm-cli.js\""

static void expect_text_or_none(const char *actual, const char *expected, const char *label) {
    if (expected != NULL) {
        check_text(actual, expected, label);
    } else {
        CHECK(actual == NULL);
    }
}

static void expect_shim(const char *text, const char *interpreter, const char *options, const char *target) {
    host_npm_shim shim;
    int out_of_memory = 0;
    CHECK(host_read_npm_shim(text, &shim, &out_of_memory) && !out_of_memory);
    expect_text_or_none(shim.interpreter, interpreter, "the interpreter");
    expect_json(shim.options, options, "its options");
    check_text(shim.target, target, "the target");
    host_free_npm_shim(&shim);
}

static void reads_the_program_and_target_of_the_shims_npm_writes(void) {
    expect_shim(SHIM_HEAD "\"%dp0%\\node_modules\\@opencode\\cli\\bin\\opencode.exe\"   %*\r\n", NULL, "[]",
                "node_modules\\@opencode\\cli\\bin\\opencode.exe");
    expect_shim(SHIM_HEAD SHIM_CHOICE("node.exe", "node") SHIM_START " " SHIM_TARGET " %*\r\n", "node", "[]",
                "node_modules\\npm\\bin\\npm-cli.js");
    expect_shim(SHIM_HEAD SHIM_CHOICE("node.exe", "node") SHIM_START "--no-warnings --stack-size=9 " SHIM_TARGET " %*",
                "node", "[\"--no-warnings\",\"--stack-size=9\"]", "node_modules\\npm\\bin\\npm-cli.js");
}

static void takes_no_other_batch_file_for_an_npm_shim(void) {
    static const char *const others[] = {
        "",
        "@node \"%~dp0app.js\" %*\r\n",
        SHIM_HEAD,
        SHIM_HEAD "\"%dp0%\\app.exe\" --flag %*\r\n",
        SHIM_HEAD "\"%dp0%\\app.exe\"   %*\r\necho done\r\n",
        SHIM_HEAD "\"%dp0%\\%APP%.exe\"   %*\r\n",
        SHIM_HEAD "@SET NODE_ENV=production\r\n" SHIM_CHOICE("node.exe", "node") SHIM_START " " SHIM_TARGET " %*\r\n",
        SHIM_HEAD SHIM_CHOICE("cmd.exe", "cmd") SHIM_START "/c " SHIM_TARGET " %*\r\n",
        SHIM_HEAD SHIM_CHOICE("CMD.exe", "CMD") SHIM_START " " SHIM_TARGET " %*\r\n",
        SHIM_HEAD SHIM_CHOICE("node.exe", "bun") SHIM_START " " SHIM_TARGET " %*\r\n",
        SHIM_HEAD SHIM_CHOICE("node.exe", "node") SHIM_START "--title=%APP% " SHIM_TARGET " %*\r\n",
        SHIM_HEAD SHIM_CHOICE("node.exe", "node") SHIM_START "a&b " SHIM_TARGET " %*\r\n",
        SHIM_HEAD SHIM_CHOICE("node.exe", "node") SHIM_START " " SHIM_TARGET "\r\n",
    };
    for (size_t index = 0; index < sizeof others / sizeof *others; index++) {
        host_npm_shim shim;
        int out_of_memory = 0;
        int read = host_read_npm_shim(others[index], &shim, &out_of_memory);
        if (read || out_of_memory) {
            fprintf(stderr, "batch file %zu was read as an npm shim\n", index);
            check_failures++;
            host_free_npm_shim(&shim);
        }
    }
}

#if defined(_WIN32)
static int same_path(const char *left, const char *right) {
    for (; left != NULL && *left != 0 && *right != 0; left++, right++) {
        if (*left != *right && !(*left == '\\' && *right == '/')) {
            return 0;
        }
    }
    return left != NULL && *left == *right;
}

/** The start the shim with an interpreter makes with node on PATH in search, and beside it when stands_beside. */
static void expect_interpreter_start(const char *label, int stands_beside, const char *found_as, const char *expected) {
    char folder[1200];
    snprintf(folder, sizeof folder, "%s/%s", scratch, label);
    write_in(folder, "shim/tool.cmd", SHIM_HEAD SHIM_CHOICE("node.exe", "node") SHIM_START "--flag " SHIM_TARGET " %*\r\n");
    char on_path[64];
    snprintf(on_path, sizeof on_path, "search/%s", found_as);
    write_in(folder, on_path, "");
    if (stands_beside) {
        write_in(folder, "shim/node.exe", "");
    }
    char *batch = runtime_joined(folder, "shim/tool.cmd");
    char *search = runtime_joined(folder, "search");
    cJSON *environment = cJSON_CreateObject();
    cJSON_AddStringToObject(environment, "Path", search);
    cJSON *arguments = parsed("[\"first\\nsecond\"]");
    int out_of_memory = 0;
    cJSON *start = host_npm_shim_start(batch, arguments, environment, &out_of_memory);
    CHECK(!out_of_memory);
    if (expected == NULL) {
        CHECK(start == NULL);
    } else {
        char *executable = runtime_joined(folder, expected);
        char *target = runtime_joined(folder, "shim/node_modules/npm/bin/npm-cli.js");
        const cJSON *passed = cJSON_GetObjectItemCaseSensitive(start, "arguments");
        CHECK(same_path(text_at(start, "executable"), executable));
        CHECK(cJSON_GetArraySize(passed) == 3);
        check_text(cJSON_GetStringValue(cJSON_GetArrayItem(passed, 0)), "--flag", "the shim's option");
        CHECK(same_path(cJSON_GetStringValue(cJSON_GetArrayItem(passed, 1)), target));
        check_text(cJSON_GetStringValue(cJSON_GetArrayItem(passed, 2)), "first\nsecond", "the argument");
        spisor_memory_release(target);
        spisor_memory_release(executable);
    }
    cJSON_Delete(start);
    cJSON_Delete(arguments);
    cJSON_Delete(environment);
    spisor_memory_release(search);
    spisor_memory_release(batch);
}

static void starts_the_interpreter_beside_the_shim_else_on_the_path_and_none_that_is_a_batch_file(void) {
    expect_interpreter_start("beside", 1, "node.exe", "shim/node.exe");
    expect_interpreter_start("on-path", 0, "node.exe", "search/node.exe");
    expect_interpreter_start("batch", 0, "node.cmd", NULL);
    expect_interpreter_start("absent", 0, "deno.exe", NULL);
}
#endif

static void expect_absence(const char *row_json, const char *message, const char *fix) {
    cJSON *row = parsed(row_json);
    int out_of_memory = 0;
    cJSON *refusal = host_absence_of(row, &out_of_memory);
    CHECK(!out_of_memory);
    expect_text_or_none(text_at(refusal, "message"), message, "why the application is absent");
    expect_text_or_none(text_at(refusal, "fix"), fix, "what to do about it");
    cJSON_Delete(refusal);
    cJSON_Delete(row);
}

static void says_why_an_application_is_absent_and_nothing_of_one_that_is_there_or_skipped(void) {
    expect_absence("{\"id\":\"claude\",\"state\":\"missing\",\"flag\":\"--application claude=npm\"}",
                   "claude is not installed and was not found",
                   "install it yourself, or run install again with --application claude=npm");
    expect_absence("{\"id\":\"claude\",\"state\":\"unavailable\"}", "claude is not installed, and nothing here can install it",
                   "install it yourself, then run install again");
    expect_absence("{\"id\":\"claude\",\"state\":\"failed\",\"unavailable\":[{\"method\":\"npm\",\"message\":\"npm said no\","
                   "\"fix\":\"ask npm\"}]}",
                   "claude could not be installed: npm said no", "ask npm");
    expect_absence("{\"id\":\"claude\",\"state\":\"skipped\"}", NULL, NULL);
    expect_absence("{\"id\":\"claude\",\"state\":\"detected\"}", NULL, NULL);
    expect_absence("{\"id\":\"claude\",\"state\":\"installed\"}", NULL, NULL);
}

static void reads_options_given_both_ways_and_refuses_an_unknown_one_or_a_missing_value(void) {
    char *given[] = {"--catalog", "one", "--plugin=a", "--plugin", "b"};
    cli_option options[2] = {{"catalog", NULL}, {"plugin", NULL}};
    char *problem = NULL;
    CHECK(cli_parse_options(5, given, options, 2, NULL, &problem));
    check_text(cli_last_value(&options[0]), "one", "catalog");
    expect_json(options[1].values, "[\"a\",\"b\"]", "plugins in order");
    cli_free_options(options, 2);
    char *unknown[] = {"--catalogue", "x"};
    CHECK(!cli_parse_options(2, unknown, options, 2, NULL, &problem));
    check_text(problem, "unknown option --catalogue", "unknown");
    spisor_memory_release(problem);
    cli_free_options(options, 2);
    char *missing[] = {"--catalog"};
    CHECK(!cli_parse_options(1, missing, options, 2, NULL, &problem));
    check_text(problem, "--catalog needs a value", "missing value");
    spisor_memory_release(problem);
    cli_free_options(options, 2);
    char *positional[] = {"stray"};
    CHECK(!cli_parse_options(1, positional, options, 2, NULL, &problem));
    check_text(problem, "one argument too many", "a stray argument is not repeated, it may be a secret");
    spisor_memory_release(problem);
    cli_free_options(options, 2);
}

static void what_stands_after_the_end_of_options_is_no_option(void) {
    cli_option options[1] = {{"catalog", NULL}};
    char *given[] = {"--catalog", "one", "tree", "--", "--catalog", "--json", "--"};
    cJSON *positionals = cJSON_CreateArray();
    char *problem = NULL;
    CHECK(cli_parse_options(7, given, options, 1, positionals, &problem));
    expect_json(options[0].values, "[\"one\"]", "the option before it");
    expect_json(positionals, "[\"tree\",\"--catalog\",\"--json\",\"--\"]", "all after it");
    spisor_memory_release(problem);
    cJSON_Delete(positionals);
    cli_free_options(options, 1);
}

int main(void) {
    snprintf(scratch, sizeof scratch, "%s/command-line-%d", RUNTIME_SCRATCH_PATH, (int)fixture_process_id());
    start_empty_directory(scratch);
    writes_the_question_to_the_terminal_and_answers_the_first_line_typed();
    answers_none_when_the_terminal_ends_before_a_line_is_typed();
    answers_none_when_there_is_no_terminal_to_open();
    names_the_controlling_terminal_of_this_operating_system();
    numbers_the_offered_methods_and_skip_and_installs_the_one_chosen_by_number();
    skips_for_skip_typed_by_name_or_number_or_an_empty_answer();
    picks_a_method_typed_by_name_and_skips_after_three_answers_that_name_none();
    asks_about_no_further_application_once_the_terminal_answers_nothing();
    asks_for_each_offered_host_by_its_label_and_takes_only_a_yes();
    asks_for_no_further_host_once_the_terminal_answers_nothing();
    runs_a_batch_file_through_the_command_shell_with_each_argument_escaped_for_both_parses();
    escapes_a_quote_and_a_trailing_backslash_as_cross_spawn_does();
    doubles_a_run_of_backslashes_before_a_quote_and_at_the_end();
    reads_the_program_and_target_of_the_shims_npm_writes();
    takes_no_other_batch_file_for_an_npm_shim();
#if defined(_WIN32)
    starts_the_interpreter_beside_the_shim_else_on_the_path_and_none_that_is_a_batch_file();
#endif
    says_why_an_application_is_absent_and_nothing_of_one_that_is_there_or_skipped();
    reads_options_given_both_ways_and_refuses_an_unknown_one_or_a_missing_value();
    what_stands_after_the_end_of_options_is_no_option();
    CHECK(runtime_remove_tree(scratch) == SPISOR_OK);
    return check_summary("command_line_test");
}
