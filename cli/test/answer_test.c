#include <string.h>

#include "allocation.h"
#include "allocation_failure.h"
#include "check.h"
#include "cli/answer.h"
#include "cli/text_width.h"
#include "failure_parts.h"

static const char *const HEADS[] = {"Tree", "Fruit", "State"};

static void start_orchard_table(cli_table *table) {
    cli_start_table(table, HEADS, 3, 2);
    const cli_cell apple[] = {{"apple", CLI_LOOK_PLAIN}, {"red and round", CLI_LOOK_PLAIN}, {"ripe", CLI_LOOK_GOOD}};
    const cli_cell pear[] = {{"a very old pear tree", CLI_LOOK_PLAIN}, {NULL, CLI_LOOK_PLAIN}, {"fallen", CLI_LOOK_BAD}};
    cli_add_row(table, apple);
    cli_add_row(table, pear);
}

static void expect_drawn(size_t width, int in_colour, const char *expected, const char *label) {
    cli_table table;
    start_orchard_table(&table);
    char *drawn = cli_drawn_table(&table, width, in_colour);
    check_text(drawn, expected, label);
    spisor_memory_release(drawn);
    cli_free_table(&table);
}

static void a_table_is_as_wide_as_its_texts_where_nothing_cuts_it(void) {
    static const char whole[] =
        "Tree                  Fruit          State\n"
        "apple                 red and round  ripe\n"
        "a very old pear tree                 fallen\n";
    expect_drawn(0, 0, whole, "no width");
    expect_drawn(43, 0, whole, "just wide enough");
}

static void the_widest_column_is_cut_first_and_says_so(void) {
    expect_drawn(36, 0,
                 "Tree           Fruit          State\n"
                 "apple          red and round  ripe\n"
                 "a very old...                 fallen\n",
                 "cut to 36");
}

static void the_vital_column_is_never_cut(void) {
    static const char *const heads[] = {"Tree", "State"};
    const cli_cell row[] = {{"an old pear tree", CLI_LOOK_PLAIN}, {"its leaves cannot be read", CLI_LOOK_BAD}};
    cli_table table;
    cli_start_table(&table, heads, 2, 1);
    cli_add_row(&table, row);
    char *drawn = cli_drawn_table(&table, 36, 0);
    check_text(drawn, "Tree       State\nan old...  its leaves cannot be read\n", "the other one is cut");
    spisor_memory_release(drawn);
    cli_free_table(&table);
}

static void without_room_for_every_column_each_row_is_put_below_the_other_whole(void) {
    expect_drawn(26, 0,
                 "Tree      Fruit     State\n"
                 "apple     red a...  ripe\n"
                 "a ver...            fallen\n",
                 "the narrowest that stands side by side");
    expect_drawn(18, 0,
                 "Tree: apple\n"
                 "Fruit: red and rou\n"
                 "nd\n"
                 "State: ripe\n"
                 "\n"
                 "Tree: a very old p\n"
                 "ear tree\n"
                 "State: fallen\n",
                 "18 columns");
    expect_drawn(25, 1,
                 "\x1b[1mTree\x1b[0m: apple\n"
                 "\x1b[1mFruit\x1b[0m: red and round\n"
                 "\x1b[1mState\x1b[0m: \x1b[32mripe\x1b[0m\n"
                 "\n"
                 "\x1b[1mTree\x1b[0m: a very old pear tre\n"
                 "e\n"
                 "\x1b[1mState\x1b[0m: \x1b[31mfallen\x1b[0m\n",
                 "in colour");
}

static void a_character_wider_than_the_terminal_ends_the_drawing_too(void) {
    static const char *const heads[] = {"T"};
    const cli_cell row[] = {{"\xe6\xa1\x9cx", CLI_LOOK_PLAIN}};
    cli_table table;
    cli_start_table(&table, heads, 1, 0);
    cli_add_row(&table, row);
    char *drawn = cli_drawn_table(&table, 1, 0);
    check_text(drawn, "T\n:\n \n\xe6\xa1\x9c\nx\n", "one column");
    spisor_memory_release(drawn);
    cli_free_table(&table);
}

static void colour_stands_around_each_text_alone_and_only_where_it_is_asked_for(void) {
    expect_drawn(0, 1,
                 "\x1b[1mTree\x1b[0m                  \x1b[1mFruit\x1b[0m          \x1b[1mState\x1b[0m\n"
                 "apple                 red and round  \x1b[32mripe\x1b[0m\n"
                 "a very old pear tree                 \x1b[31mfallen\x1b[0m\n",
                 "in colour");
}

static void what_would_move_the_cursor_is_made_visible(void) {
    static const char *const heads[] = {"Tree"};
    const cli_cell sly[] = {{"fig\x1b[2J\nfake", CLI_LOOK_PLAIN}};
    cli_table table;
    cli_start_table(&table, heads, 1, 0);
    cli_add_row(&table, sly);
    char *drawn = cli_drawn_table(&table, 0, 0);
    check_text(drawn, "Tree\nfig\\x1b[2J\\x0afake\n", "escaped");
    spisor_memory_release(drawn);
    cli_free_table(&table);
}

static void a_text_is_measured_in_columns_and_never_cut_within_a_character(void) {
    static const char cherry[] = "\xe6\xa1\x9c\xe6\xa1\x83";
    static const char combined[] = "e\xcc\x81t\xc3\xa9";
    CHECK(cli_text_width(cherry, strlen(cherry)) == 4);
    CHECK(cli_fitting_length(cherry, 3) == 3);
    CHECK(cli_text_width(combined, strlen(combined)) == 3);
    CHECK(cli_fitting_length(combined, 1) == 3);
    CHECK(cli_text_width("\xff\xc3", 2) == 2);
}

static void the_pictures_among_the_signs_are_two_columns_wide(void) {
    static const char *const wide[] = {"\xe2\x9c\x85", "\xe2\xad\x90", "\xe2\x8c\x9a", "\xf0\x9f\x9f\xa2"};
    for (size_t index = 0; index < sizeof wide / sizeof *wide; index++) {
        CHECK(cli_text_width(wide[index], strlen(wide[index])) == 2);
    }
    CHECK(cli_text_width("\xe2\x9c\x93", 3) == 1);
}

static void json_is_asked_for_wherever_the_option_stands_before_the_end_of_options(void) {
    char first[] = "apple";
    char option[] = "--json";
    char last[] = "pear";
    char *arguments[] = {first, option, last, NULL};
    int count = 3;
    CHECK(cli_take_json_option(&count, arguments) && count == 2 && arguments[0] == first && arguments[1] == last);
    CHECK(!cli_take_json_option(&count, arguments) && count == 2);
    char end[] = "--";
    char *passed_on[] = {option, end, option, NULL};
    count = 3;
    CHECK(cli_take_json_option(&count, passed_on) && count == 2 && passed_on[0] == end && passed_on[1] == option);
    CHECK(!cli_take_json_option(&count, passed_on) && count == 2);
}

static void a_table_that_ran_out_of_memory_anywhere_is_never_drawn_in_part(size_t width) {
    int ran_whole = 0;
    spisor_memory_fail_at(0);
    cli_table whole;
    start_orchard_table(&whole);
    spisor_memory_release(cli_drawn_table(&whole, width, 1));
    uint64_t allocations = spisor_memory_attempts();
    cli_free_table(&whole);
    for (uint64_t attempt = 1; !ran_whole; attempt++) {
        int64_t before = spisor_memory_live_blocks();
        spisor_memory_fail_at(attempt);
        cli_table table;
        start_orchard_table(&table);
        char *drawn = cli_drawn_table(&table, width, 1);
        ran_whole = ends_failure_loop("a table", attempt, allocations, spisor_memory_failed());
        spisor_memory_fail_at(0);
        CHECK(ran_whole == (drawn != NULL));
        spisor_memory_release(drawn);
        cli_free_table(&table);
        CHECK(spisor_memory_live_blocks() == before);
    }
}

int main(void) {
    a_table_is_as_wide_as_its_texts_where_nothing_cuts_it();
    the_widest_column_is_cut_first_and_says_so();
    the_vital_column_is_never_cut();
    without_room_for_every_column_each_row_is_put_below_the_other_whole();
    a_character_wider_than_the_terminal_ends_the_drawing_too();
    colour_stands_around_each_text_alone_and_only_where_it_is_asked_for();
    what_would_move_the_cursor_is_made_visible();
    a_text_is_measured_in_columns_and_never_cut_within_a_character();
    the_pictures_among_the_signs_are_two_columns_wide();
    json_is_asked_for_wherever_the_option_stands_before_the_end_of_options();
    a_table_that_ran_out_of_memory_anywhere_is_never_drawn_in_part(36);
    a_table_that_ran_out_of_memory_anywhere_is_never_drawn_in_part(18);
    return check_summary("cli_answer_test");
}
