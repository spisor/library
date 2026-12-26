#ifndef RUNTIME_FETCH_FILE_H
#define RUNTIME_FETCH_FILE_H

#include <stdint.h>

#include "download/fetch.h"

/**
 * Copies the file a file: url names to staging, a path of the caller's own that nothing else writes, hashing it as it
 * is written and keeping it only when it matches sha256 (NULL takes any), bounded by max_bytes when limited. The
 * answer is settled as download settles one, so a caller reads both the same way. staging is created only where
 * nothing stands, never through a link at its name, and on POSIX readable by its owner alone; once created it is
 * removed on any failure, a stop from any thread included, which ends it as download ends a cancelled transfer.
 *
 * @implNote download fetches no file: url, and a local catalog and the tests serve one, so this copy stays spisor's.
 */
void runtime_fetch_file_url(const char *url, const char *staging, const char *sha256, int limited,
                            uint64_t max_bytes, download_cancel *stop, download_answer *answer);

/**
 * Makes every file: fetch whose url contains containing wait milliseconds first, or until it is stopped; NULL makes none
 * wait.
 *
 * @implNote Defined only when SPISOR_FETCH_TEST_HOOKS is set, which only the test's own build of the fetch sources
 * does.
 */
void runtime_fetch_stall_file_urls(const char *containing, unsigned milliseconds);

/**
 * Names every staging file `<destination's folder>/.fetch-<part>.partial`, so a test can plant something there; NULL
 * restores the random part.
 *
 * @implNote Defined only when SPISOR_FETCH_TEST_HOOKS is set.
 */
void runtime_fetch_use_staging_part(const char *part);

#endif
