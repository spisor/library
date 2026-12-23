#ifndef RUNTIME_SAME_PLACE_H
#define RUNTIME_SAME_PLACE_H

/**
 * Whether left and right name one folder or file: by their spelling, or as the system tells what each leads to, links
 * followed. -1 when memory runs out.
 */
int runtime_is_same_place(const char *left, const char *right);

#endif
