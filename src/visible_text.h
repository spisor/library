#ifndef SPISOR_VISIBLE_TEXT_H
#define SPISOR_VISIBLE_TEXT_H

/** text with what a terminal acts on or hides made visible, as cli_printable of cli/output.h answers it; freed, NULL when memory runs out. */
char *spisor_visible_text(const char *text);

#endif
