#ifndef CLI_TEXT_WIDTH_H
#define CLI_TEXT_WIDTH_H

#include <stddef.h>

/** The columns a terminal gives the first length bytes of the UTF-8 text. */
size_t cli_text_width(const char *text, size_t length);

/** The bytes of the longest beginning of text that takes at most width columns and cuts no character. */
size_t cli_fitting_length(const char *text, size_t width);

#endif
