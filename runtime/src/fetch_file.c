#if !defined(_WIN32)
#define _POSIX_C_SOURCE 200809L
#endif

#include "fetch_file.h"
#include "allocation.h"
#include "ascii.h"
#include "path_separator.h"

#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#if defined(_WIN32)
#include <windows.h>
#else
#include <time.h>
#endif

#include "download/sha256.h"
#include "file_stream.h"
#include "pause.h"
#include "paths.h"
#include "prepared_undo.h"
#include "stopping.h"

#define FILE_CHUNK 65536
#define STALL_STEP_MILLISECONDS 10u
#define FILE_URL_READ_FIX "check that the local catalog's files are where its index says"
#define FILE_UNWRITABLE_FIX "free the cached file or point SPISOR_CACHE at a writable directory, then try again"

static void file_refuse(download_answer *answer, const char *fix, const char *format, ...) {
    va_list arguments;
    va_start(arguments, format);
    vsnprintf(answer->detail, sizeof answer->detail, format, arguments);
    va_end(arguments);
    answer->outcome = DOWNLOAD_REFUSED;
    answer->fix = fix;
}

static void file_out_of_memory(download_answer *answer) {
    answer->outcome = DOWNLOAD_OUT_OF_MEMORY;
}

typedef enum decoding {
    DECODED,
    ENCODED_SEPARATOR,
    UNDECODABLE
} decoding;

static decoding percent_decode(const char *encoded, size_t length, char *decoded) {
    size_t written = 0;
    for (size_t index = 0; index < length; index++) {
        if (encoded[index] != '%') {
            decoded[written++] = encoded[index];
            continue;
        }
        if (index + 2 >= length || spisor_hex_value(encoded[index + 1]) < 0 ||
            spisor_hex_value(encoded[index + 2]) < 0) {
            return UNDECODABLE;
        }
        int byte = spisor_hex_value(encoded[index + 1]) * 16 + spisor_hex_value(encoded[index + 2]);
        if (spisor_is_host_separator((char)byte)) {
            return ENCODED_SEPARATOR;
        }
        if (byte == 0) {
            return UNDECODABLE;
        }
        decoded[written++] = (char)byte;
        index += 2;
    }
    decoded[written] = 0;
    return DECODED;
}

#if defined(_WIN32)
static int is_drive_path(const char *path) {
    char letter = (char)(path[1] | 0x20);
    return path[0] == '/' && letter >= 'a' && letter <= 'z' && path[2] == ':' && (path[3] == '/' || path[3] == 0);
}

static int make_local(char *decoded) {
    if (!is_drive_path(decoded)) {
        return 0;
    }
    memmove(decoded, decoded + 1, strlen(decoded));
    for (char *at = decoded; *at != 0; at++) {
        *at = *at == '/' ? '\\' : *at;
    }
    return 1;
}
#else
static int make_local(char *decoded) {
    return decoded[0] == '/';
}
#endif

/**
 * @implNote Matches Node's fileURLToPath: an encoded "/" (and on Windows an encoded "\") is refused rather than decoded, so a url can never name a different path than
 * the one a containment check saw, and on Windows the path must start with a drive letter.
 */
static char *local_path_of(const char *url, const char *path, download_answer *answer) {
    size_t length = strcspn(path, "?#");
    char *decoded = spisor_memory_allocate(length + 1);
    if (decoded == NULL) {
        file_out_of_memory(answer);
        return NULL;
    }
    decoding result = percent_decode(path, length, decoded);
    if (result != DECODED) {
        spisor_memory_release(decoded);
        if (result == ENCODED_SEPARATOR) {
            file_refuse(answer, "name the file by a file url whose path separators are plain slashes",
                                 "%s carries an encoded path separator, which could name a different path", url);
        } else {
            file_refuse(answer, FILE_URL_READ_FIX, "%s carries an escape that names no file", url);
        }
        return NULL;
    }
    if (!make_local(decoded)) {
        spisor_memory_release(decoded);
        file_refuse(answer, FILE_URL_READ_FIX, "%s names no absolute path on this system", url);
        return NULL;
    }
    return decoded;
}

static int is_local_host(const char *host, size_t length) {
    static const char localhost[] = "localhost";
    if (length == 0) {
        return 1;
    }
    if (length != sizeof localhost - 1) {
        return 0;
    }
    for (size_t index = 0; index < length; index++) {
        if ((host[index] | 0x20) != localhost[index]) {
            return 0;
        }
    }
    return 1;
}

static const char *path_after_authority(const char *url, download_answer *answer) {
    const char *rest = url + strlen("file:");
    if (strncmp(rest, "//", 2) != 0) {
        return rest;
    }
    const char *host = rest + 2;
    size_t host_length = strcspn(host, "/?#");
    if (!is_local_host(host, host_length)) {
        file_refuse(answer, "serve remote files over https and local ones by a file url with no host",
                             "%s names the host %.*s, which would read from a network share", url, (int)host_length,
                             host);
        return NULL;
    }
    return host + host_length;
}

static void refuse_unwritable(const char *path, download_answer *answer) {
    file_refuse(answer, FILE_UNWRITABLE_FIX, "%s could not be written", path);
    answer->outcome = DOWNLOAD_UNWRITABLE;
}

/** Copies the source into the open staging file, hashing it; 0 with the answer settled once it cannot go on. */
static int copy_and_hash(FILE *source, FILE *target, const char *url, const char *staging, int limited,
                         uint64_t max_bytes, download_cancel *stop, download_answer *answer) {
    uint8_t *chunk = spisor_memory_allocate(FILE_CHUNK);
    if (chunk == NULL) {
        file_out_of_memory(answer);
        return 0;
    }
    download_sha256 hash;
    download_sha256_start(&hash);
    uint64_t bytes = 0;
    size_t read;
    int copied = 1;
    while (copied && (read = fread(chunk, 1, FILE_CHUNK, source)) > 0) {
        if (runtime_is_stopped(stop)) {
            answer->outcome = DOWNLOAD_CANCELLED;
            copied = 0;
        } else if (limited && read > max_bytes - bytes) {
            answer->outcome = DOWNLOAD_TOO_LARGE;
            copied = 0;
        } else if (fwrite(chunk, 1, read, target) != read) {
            refuse_unwritable(staging, answer);
            copied = 0;
        } else {
            download_sha256_add(&hash, chunk, read);
            bytes += read;
        }
    }
    spisor_memory_release(chunk);
    if (copied && ferror(source)) {
        file_refuse(answer, FILE_URL_READ_FIX, "%s could not be read to its end", url);
        copied = 0;
    }
    download_sha256_hex(&hash, answer->sha256);
    answer->bytes = bytes;
    return copied;
}

/**
 * Writes the source to staging and checks its hash. staging is created only where nothing stands, never through a link
 * at its name, so something planted there makes the copy UNWRITABLE and is left as it was; once created, staging is
 * removed on any failure, the answer settled.
 */
static void copy_to_staging(FILE *source, const char *url, const char *staging, const char *sha256, int limited,
                            uint64_t max_bytes, download_cancel *stop, download_answer *answer) {
    int out_of_memory;
    FILE *target = runtime_open_file(staging, RUNTIME_FILE_CREATE_NEW, &out_of_memory);
    if (target == NULL) {
        if (out_of_memory) {
            file_out_of_memory(answer);
        } else {
            refuse_unwritable(staging, answer);
        }
        return;
    }
    int copied = copy_and_hash(source, target, url, staging, limited, max_bytes, stop, answer);
    int closed = fclose(target) == 0;
    if (copied && !closed) {
        refuse_unwritable(staging, answer);
        copied = 0;
    }
    if (copied && sha256 != NULL && strcmp(answer->sha256, sha256) != 0) {
        answer->outcome = DOWNLOAD_HASH_MISMATCH;
        copied = 0;
    }
    if (copied) {
        answer->outcome = DOWNLOAD_RECEIVED;
    } else {
        spisor_remove_file_in_place(staging);
    }
}

#ifdef SPISOR_FETCH_TEST_HOOKS
static const char *stalled_url_part = NULL;
static unsigned stall_milliseconds = 0;

void runtime_fetch_stall_file_urls(const char *containing, unsigned milliseconds) {
    stalled_url_part = containing;
    stall_milliseconds = milliseconds;
}

static void stall_if_asked(const char *url, download_cancel *stop) {
    if (stalled_url_part == NULL || strstr(url, stalled_url_part) == NULL) {
        return;
    }
    for (unsigned waited = 0; waited < stall_milliseconds && !runtime_is_stopped(stop); waited += STALL_STEP_MILLISECONDS) {
        runtime_pause_milliseconds(STALL_STEP_MILLISECONDS);
    }
}
#else
static void stall_if_asked(const char *url, download_cancel *stop) {
    (void)url;
    (void)stop;
}
#endif

void runtime_fetch_file_url(const char *url, const char *staging, const char *sha256, int limited,
                            uint64_t max_bytes, download_cancel *stop, download_answer *answer) {
    const char *path = path_after_authority(url, answer);
    char *local = path == NULL ? NULL : local_path_of(url, path, answer);
    if (local == NULL) {
        return;
    }
    stall_if_asked(url, stop);
    int out_of_memory;
    FILE *source = runtime_open_file(local, RUNTIME_FILE_READ, &out_of_memory);
    spisor_memory_release(local);
    if (source == NULL && out_of_memory) {
        file_out_of_memory(answer);
        return;
    }
    if (source == NULL) {
        file_refuse(answer, FILE_URL_READ_FIX, "%s could not be read", url);
        return;
    }
    copy_to_staging(source, url, staging, sha256, limited, max_bytes, stop, answer);
    fclose(source);
}
