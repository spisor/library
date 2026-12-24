#ifndef RUNTIME_TEXT_APPEND_H
#define RUNTIME_TEXT_APPEND_H

/** Appends a formatted text to `*text`, NULL for none yet, moving it; 0 when memory runs out, `*text` left as it was. */
int runtime_append_text(char **text, const char *format, ...);

#endif
