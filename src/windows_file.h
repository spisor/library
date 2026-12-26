#ifndef SPISOR_WINDOWS_FILE_H
#define SPISOR_WINDOWS_FILE_H

#if defined(_WIN32)
#include <stdio.h>
#include <wchar.h>

#include "spisor/status.h"

/**
 * Opens the UTF-8 path as a binary stream, for reading an existing file or, with writing, creating or
 * truncating one; NULL when it cannot be opened, with *out_of_memory set when memory ran out.
 *
 * @implNote Opened through CreateFileW sharing read, write and delete, then handed to the C runtime with
 * _open_osfhandle, because _wfopen shares no delete access: a reader holding a file open made every
 * MoveFileExW that replaces it fail, so one host replacing a hint, a marker or a cached file failed
 * whenever another happened to be reading it.
 */
FILE *spisor_windows_open(const char *path, int writing, int *out_of_memory);

/**
 * GetFileAttributesW's answer for path, which waits up to a second for a file being replaced; the last error is of the
 * last look, or ERROR_NOT_ENOUGH_MEMORY.
 */
unsigned long spisor_windows_attributes(const wchar_t *path);

/**
 * CreateFileW's handle for path, sharing everything, tried for a second while another program holds the file without
 * sharing, as a scanner or a backup does for a moment, or while it is being replaced; the last error is as
 * spisor_windows_attributes leaves it.
 */
void *spisor_windows_handle(const wchar_t *path, unsigned long access, unsigned long disposition, unsigned long flags);

/**
 * Whether file, whose bytes are all written, may take the name path: a program's bytes are put on the disk first, which
 * is 0 when they cannot be, and any other file may at once.
 *
 * @implNote A power cut after the rename would else leave the name with none of the bytes, and no command starts
 * through a spisor-boot of nothing.
 */
int spisor_windows_is_ready_for(FILE *file, const char *path);

/** Creates the UTF-8 path as spisor_windows_open does for writing, but only when nothing stands there yet, a link included. */
FILE *spisor_windows_create_new(const char *path, int *out_of_memory);

/**
 * Renames from over to, replacing it, as one step. 1 on success; 0 otherwise, with *out_of_memory set when
 * memory ran out converting the paths.
 *
 * @implNote Retried a bounded number of times on a sharing violation or access denied, which is what a
 * replace meets while another process (a virus scanner, the search indexer, or a reader opened by
 * older code) briefly holds the destination. Access denied on a directory or a read-only file can never
 * clear, so it is answered at once, as is any other failure. An .exe that runs as an image (a command shim
 * in use) stays on the disk as <to>.old, or <to>.old-<n> when an earlier one still runs, and from takes its place
 * without a moment in which nothing stands there. A disk without hard links has such a moment, for there the image is
 * renamed aside first; when neither can be done the retries above still run.
 */
int spisor_windows_move_over(const char *from, const char *to, int *out_of_memory);

/** spisor_windows_move_over's rename and retries for wide paths, allocating nothing; no running image is set aside. */
int spisor_windows_move_wide_over(const wchar_t *from, const wchar_t *to);

/**
 * Deletes every <path>.old and <path>.old-<n> a replace set aside for the .exe path, answering how many are
 * left because their image still runs, or -1 when memory runs out; nothing is touched for a path that is no .exe.
 */
int spisor_windows_remove_set_aside(const char *path);

/** SPISOR_OK when nothing stands at the .exe path while a replace set one aside, else REFUSED or OUT_OF_MEMORY. */
spisor_status spisor_windows_is_only_set_aside(const char *path);

/** Renames the newest file a replace set aside for the .exe path back to it; as above, REFUSED also when it cannot. */
spisor_status spisor_windows_restore_set_aside(const char *path);

/**
 * Renames the directory from to to, which must not exist. 1 on success; 0 at once when to exists
 * (ERROR_ALREADY_EXISTS), which the caller judges.
 *
 * @implNote Retried as spisor_windows_move_over retries, on a sharing violation or access denied, which
 * is what a move meets while a virus scanner reads a fresh file inside the folder.
 */
int spisor_windows_move_directory(const char *from, const char *to);
#endif

#endif
