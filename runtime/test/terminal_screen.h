#ifndef RUNTIME_TEST_TERMINAL_SCREEN_H
#define RUNTIME_TEST_TERMINAL_SCREEN_H

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

/**
 * @file
 * What a terminal shows, made from the bytes written to it: the text of each line, no colours. It follows what moves the
 * cursor and what clears, which is all a program of pages and the console of Windows write besides text.
 */

#define SCREEN_LINES 24
#define SCREEN_MOST_COLUMNS 120
#define SCREEN_CELL_SIZE 5
#define SCREEN_COMMAND_SIZE 128

typedef enum screen_state {
    SCREEN_PLAIN,
    SCREEN_ESCAPED,
    SCREEN_COMMAND,
    /** Inside a text for the terminal itself, such as its title. */
    SCREEN_STRING,
    SCREEN_CHARACTER_SET
} screen_state;

typedef struct terminal_screen {
    int columns;
    int line;
    int column;
    int saved_line;
    int saved_column;
    screen_state state;
    char command[SCREEN_COMMAND_SIZE];
    size_t command_length;
    char cells[SCREEN_LINES][SCREEN_MOST_COLUMNS][SCREEN_CELL_SIZE];
} terminal_screen;

static inline int screen_within(int value, int least, int most) {
    return value < least ? least : value > most ? most : value;
}

static inline void screen_clear(terminal_screen *screen, int line, int from, int to) {
    for (int column = from; column < to && column < screen->columns; column++) {
        snprintf(screen->cells[line][column], SCREEN_CELL_SIZE, " ");
    }
}

static inline void screen_clear_lines(terminal_screen *screen, int from, int to) {
    for (int line = from; line < to; line++) {
        screen_clear(screen, line, 0, screen->columns);
    }
}

static inline void screen_start(terminal_screen *screen, int columns) {
    memset(screen, 0, sizeof *screen);
    screen->columns = columns;
    screen_clear_lines(screen, 0, SCREEN_LINES);
}

static inline void screen_next_line(terminal_screen *screen) {
    if (screen->line < SCREEN_LINES - 1) {
        screen->line++;
        return;
    }
    memmove(screen->cells[0], screen->cells[1], sizeof screen->cells[0] * (SCREEN_LINES - 1));
    screen_clear_lines(screen, SCREEN_LINES - 1, SCREEN_LINES);
}

/** Puts a byte of a character, the ones after its first into the cell that one went to. */
static inline void screen_put(terminal_screen *screen, unsigned char byte) {
    if ((byte & 0xC0) == 0x80) {
        char *cell = screen->cells[screen->line][screen_within(screen->column - 1, 0, screen->columns - 1)];
        size_t length = strlen(cell);
        if (length < SCREEN_CELL_SIZE - 1) {
            cell[length] = (char)byte;
            cell[length + 1] = '\0';
        }
        return;
    }
    if (screen->column >= screen->columns) {
        screen->column = 0;
        screen_next_line(screen);
    }
    char *cell = screen->cells[screen->line][screen->column++];
    cell[0] = (char)byte;
    cell[1] = '\0';
}

/** The number at place in the command, or otherwise for none. */
static inline int screen_number(const terminal_screen *screen, int place, int otherwise) {
    const char *at = screen->command;
    for (; place > 0 && at != NULL; place--) {
        at = strchr(at, ';');
        at = at == NULL ? NULL : at + 1;
    }
    int number = at == NULL ? 0 : atoi(at);
    return number == 0 ? otherwise : number;
}

static inline void screen_move(terminal_screen *screen, int line, int column) {
    screen->line = screen_within(line, 0, SCREEN_LINES - 1);
    screen->column = screen_within(column, 0, screen->columns - 1);
}

static inline void screen_erase(terminal_screen *screen, char what) {
    int mode = screen_number(screen, 0, 0);
    screen_clear(screen, screen->line, mode == 0 ? screen->column : 0, mode == 1 ? screen->column + 1 : screen->columns);
    if (what == 'J' && mode != 1) {
        screen_clear_lines(screen, mode == 0 ? screen->line + 1 : 0, SCREEN_LINES);
    }
}

static inline void screen_obey(terminal_screen *screen, char what) {
    int count = screen_number(screen, 0, 1);
    switch (what) {
    case 'H':
    case 'f':
        screen_move(screen, count - 1, screen_number(screen, 1, 1) - 1);
        break;
    case 'A':
        screen_move(screen, screen->line - count, screen->column);
        break;
    case 'B':
        screen_move(screen, screen->line + count, screen->column);
        break;
    case 'C':
        screen_move(screen, screen->line, screen->column + count);
        break;
    case 'D':
        screen_move(screen, screen->line, screen->column - count);
        break;
    case 'G':
        screen_move(screen, screen->line, count - 1);
        break;
    case 'd':
        screen_move(screen, count - 1, screen->column);
        break;
    case 'X':
        screen_clear(screen, screen->line, screen->column, screen->column + count);
        break;
    case 'J':
    case 'K':
        screen_erase(screen, what);
        break;
    case 'h':
    case 'l':
        if (strcmp(screen->command, "?1049") == 0) {
            screen_clear_lines(screen, 0, SCREEN_LINES);
        }
        break;
    default:
        break;
    }
}

static inline void screen_take_plain(terminal_screen *screen, unsigned char byte) {
    if (byte == 0x1B) {
        screen->state = SCREEN_ESCAPED;
    } else if (byte == '\r') {
        screen->column = 0;
    } else if (byte == '\n') {
        screen_next_line(screen);
    } else if (byte == '\b') {
        screen_move(screen, screen->line, screen->column - 1);
    } else if (byte >= ' ') {
        screen_put(screen, byte);
    }
}

static inline void screen_take_escaped(terminal_screen *screen, unsigned char byte) {
    screen->state = SCREEN_PLAIN;
    screen->command_length = 0;
    if (byte == '[') {
        screen->state = SCREEN_COMMAND;
    } else if (byte == ']' || byte == 'P') {
        screen->state = SCREEN_STRING;
    } else if (byte == '(' || byte == ')') {
        screen->state = SCREEN_CHARACTER_SET;
    } else if (byte == '7') {
        screen->saved_line = screen->line;
        screen->saved_column = screen->column;
    } else if (byte == '8') {
        screen_move(screen, screen->saved_line, screen->saved_column);
    }
}

static inline void screen_take_command(terminal_screen *screen, unsigned char byte) {
    if (byte >= 0x40 && byte <= 0x7E) {
        screen->command[screen->command_length] = '\0';
        screen->state = SCREEN_PLAIN;
        screen_obey(screen, (char)byte);
    } else if (screen->command_length < SCREEN_COMMAND_SIZE - 1) {
        screen->command[screen->command_length++] = (char)byte;
    }
}

static inline void screen_take(terminal_screen *screen, unsigned char byte) {
    switch (screen->state) {
    case SCREEN_ESCAPED:
        screen_take_escaped(screen, byte);
        break;
    case SCREEN_COMMAND:
        screen_take_command(screen, byte);
        break;
    case SCREEN_STRING:
        screen->state = byte == 0x07 ? SCREEN_PLAIN : byte == 0x1B ? SCREEN_CHARACTER_SET : SCREEN_STRING;
        break;
    case SCREEN_CHARACTER_SET:
        screen->state = SCREEN_PLAIN;
        break;
    default:
        screen_take_plain(screen, byte);
        break;
    }
}

/** What stands on the screen, each line without the spaces at its end, in fixed storage. */
static inline const char *screen_text(const terminal_screen *screen) {
    static char text[SCREEN_LINES * SCREEN_MOST_COLUMNS * SCREEN_CELL_SIZE + SCREEN_LINES + 1];
    size_t length = 0;
    for (int line = 0; line < SCREEN_LINES; line++) {
        size_t end = length;
        for (int column = 0; column < screen->columns; column++) {
            const char *cell = screen->cells[line][column];
            memcpy(text + length, cell, strlen(cell));
            length += strlen(cell);
            end = strcmp(cell, " ") == 0 ? end : length;
        }
        length = end;
        text[length++] = '\n';
    }
    text[length] = '\0';
    return text;
}

#endif
