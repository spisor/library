#ifndef RUNTIME_INSTALL_REGISTER_NATIVE_H
#define RUNTIME_INSTALL_REGISTER_NATIVE_H

#include "cJSON.h"
#include "install_run.h"

/**
 * Has the program of the native host row names, {id}, register itself, as a finish_row of install_finish.c: it is
 * started as
 *
 *     <program> register --result <file> --portable <folder> --state <folder> --cache <folder>
 *
 * in run's environment, registers itself in the folders it was handed, and in no others whatever the environment or the
 * machine's defaults are, through hosts' register_host and changes' settle, and ends with 0 having written to the file
 *
 *     {home, commands, refusedCommands, entry: {written, left?: [{path, reason, fix}]}}
 *
 * or {missing: {message, fix}} where the application it is for is not there, which is as good as done until the next
 * install; or ends with anything else having written {refused: {message, fix}}. The report's loaders get a row of its
 * {id, label} and what it wrote. A program that crashed, wrote nothing or did not register is reported by its label.
 */
int runtime_install_finish_native_host(runtime_install_run *run, const cJSON *row, int *done);

#endif
