#ifndef PROGRAM_CACHE_FILES_H
#define PROGRAM_CACHE_FILES_H

/**
 * @file
 * What the entry of a native host may name in the cache, the folder spisor_program_cache answers. Each path stays the
 * same over every update. Every text is freed with spisor_memory_release, and NULL when memory runs out.
 */

/** The program that starts the version in use of a host, given the host's id and then its arguments. */
char *spisor_program_starter(const char *cache);

/**
 * The file that says which versions are in use, for an entry that runs without the starter; it is replaced at once, so
 * a reader sees one set or the next. A reader may rely on this much of it, whatever else it holds: it is one JSON
 * object, whose `items` has a member for everything in use, named by its id, with its `version` as text. No file means
 * that nothing is installed.
 */
char *spisor_program_set_file(const char *cache);

/** What the user runs to mend a broken install, as a sentence that names an installed spisor-host by its path. */
char *spisor_program_mend_fix(const char *cache);

#endif
