#define _POSIX_C_SOURCE 200809L

#include "nameless_file.h"

#include <errno.h>
#include <fcntl.h>
#include <stdlib.h>
#include <sys/stat.h>
#include <unistd.h>

#include "allocation.h"

#define FALLBACK_FOLDER "/tmp"

/** Opens the reading end of the file at path, which write_end writes, then takes its name away; 0 or the errno. */
static int take_name(const char *path, int write_end, int *read_end) {
    *read_end = open(path, O_RDONLY | O_CLOEXEC);
    int error = *read_end < 0 || fcntl(write_end, F_SETFD, FD_CLOEXEC) != 0 ? errno : 0;
    if (unlink(path) != 0 && error == 0) {
        error = errno;
    }
    return error;
}

static void close_open(int *descriptor) {
    if (*descriptor >= 0) {
        close(*descriptor);
    }
    *descriptor = -1;
}

static const char *temporary_folder(void) {
    const char *named = getenv(SPISOR_NAMELESS_FILE_VARIABLE);
    return named == NULL || *named == '\0' ? FALLBACK_FOLDER : named;
}

char *spisor_nameless_file_folder(void) {
    const char *folder = temporary_folder();
    return spisor_joined_text(&folder, 1);
}

int spisor_is_nameless_file_refused_by_folder(unsigned long error) {
    return error != ENOMEM && error != EMFILE && error != ENFILE;
}

int spisor_open_nameless_file(spisor_stream *write_end, spisor_stream *read_end, unsigned long *error) {
    const char *parts[] = {temporary_folder(), "/spisor-XXXXXX"};
    char *path = spisor_joined_text(parts, 2);
    *read_end = -1;
    *write_end = path == NULL ? -1 : mkstemp(path);
    int reason = path == NULL ? ENOMEM : *write_end < 0 ? errno : take_name(path, *write_end, read_end);
    spisor_memory_release(path);
    if (reason != 0) {
        close_open(write_end);
        close_open(read_end);
    }
    *error = (unsigned long)reason;
    return reason == 0;
}

uint64_t spisor_nameless_file_bytes(spisor_stream read_end) {
    struct stat status;
    return fstat(read_end, &status) == 0 ? (uint64_t)status.st_size : 0;
}
