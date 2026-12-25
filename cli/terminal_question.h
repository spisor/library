#ifndef CLI_TERMINAL_QUESTION_H
#define CLI_TERMINAL_QUESTION_H

/** Where a question is asked: the file read for the answer and the file the question is written to. */
typedef struct cli_terminal {
    const char *input;
    const char *output;
} cli_terminal;

/** The controlling terminal of this OS: /dev/tty, or CONIN$ and CONOUT$ on Windows. */
cli_terminal cli_controlling_terminal(void);

/**
 * Whether this process's standard input and output are both a terminal, which a terminal interface draws on.
 *
 * @implNote Defined in terminal_attached.c, whose test build also answers 1 when SPISOR_TEST_TERMINAL_ATTACHED is 1, so
 * a test can take the terminal path on Windows, where it cannot hand a child a console it reads as attached; nothing a
 * user passes reaches the release build's.
 */
int cli_terminal_attached(void);

/**
 * Whether standard output is a terminal, judged as cli_terminal_attached judges both.
 *
 * @implNote What tells that somebody sees a question: a program run without a window still has a console it can open and
 * read, where nobody ever answers.
 */
int cli_output_is_terminal(void);

/** Whether standard error is a terminal, judged as cli_terminal_attached judges the other two. */
int cli_error_is_terminal(void);

/**
 * Asks question on terminal and answers the first line typed, trimmed, freed; NULL when there is
 * no terminal to open or it ends before a line. What was typed before the question stood there answers nothing.
 *
 * @implNote Never reads standard input: under curl | sh that is the script itself. Each call opens and
 * closes the terminal, so nothing is held between questions.
 */
char *cli_ask_on_terminal(const char *question, const cli_terminal *terminal);

#endif
