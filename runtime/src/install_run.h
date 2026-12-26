#ifndef RUNTIME_INSTALL_RUN_H
#define RUNTIME_INSTALL_RUN_H

#include "cJSON.h"
#include "directory_tree.h"
#include "download/cancel.h"
#include "fetch_many.h"

/** One install: what it was given, the catalog it read, the set it prepares and the report it is filling. */
typedef struct runtime_install_run {
    const cJSON *places;
    const char *portable;
    const char *state;
    const char *cache;
    const cJSON *environment;
    const cJSON *choices;
    const char *platform;
    /** What the run knows of the servers of its files, or NULL. */
    runtime_failing_servers *servers;
    cJSON *catalog;
    cJSON *report;
    /** The command names the user approved taking from what holds them, an array of texts, or NULL for none. */
    const cJSON *approved_commands;
    /** The ids of the native hosts the user chose, an array of texts, or NULL for none. */
    const cJSON *hosts;
    /** The merged settings, whose plugins.<id>.pin holds an item to its version, or NULL for none. */
    const cJSON *values;
    /** The set being prepared, runtime_start_draft's, and the id and version of each item this run stored. */
    cJSON *draft;
    cJSON *stored;
    /** Whether no set was in use when the draft was started, and whether something it needs could not be stored. */
    int is_first;
    int is_incomplete;
    /** The id and version of every item in use when the draft was started. */
    cJSON *in_use;
    /** The record that keeps a sweep away from what is stored and not in use yet, and what it names. */
    char *hold;
    cJSON *held;
    /** hold's removal, prepared before it is written, so that an install memory ran out in leaves none. */
    runtime_file_removal *hold_removal;
    /**
     * Hands the report to who takes it, 0 when memory runs out, called before the set in use is written as finished, so
     * that a finished install never answers that memory ran out; NULL for a finish that nobody takes a report of.
     */
    int (*take_report)(void *taker);
    void *taker;
    /** Ends what the run is fetching or unpacking, NULL for a run nobody stops. */
    download_cancel *stop;
} runtime_install_run;

/**
 * The id ecosystem installs run under and record their references for, and the host spisor-boot runs
 * for every command a loader holds and every entry an application starts.
 */
#define RUNTIME_ECOSYSTEM_HOST_ID "spisor-host"

/**
 * Settles every catalog application into the report's applications, one row each, installing through a
 * method only the ones choices name, and lists in missing each application with methods to choose
 * from and no choice yet. 1 on success; 0 with *refusal set for a choice naming an unknown application or
 * a method that is not offered, before anything is installed, or with none when memory runs out.
 */
int runtime_install_resolve_applications(runtime_install_run *run, cJSON **refusal);

/**
 * Whether a loader or a native host of the catalog asks for each command the user approved taking over; 0 with
 * *refusal naming the first none asks for and the commands there are, or with none when memory runs out. One is not
 * refused while the commands of one of them cannot be read, which the install then reports.
 */
int runtime_install_knows_commands(const runtime_install_run *run, cJSON **refusal);

/**
 * Registers loader id at version, installed in run's cache, as install registers it: its application
 * from the host.json that version carries, the provenance its registration already records kept, and the
 * commands its host.json asks for requested again. Answers what hosts.register answers, or NULL with
 * *refusal set, or with none when memory runs out. run's report needs only an applications array.
 */
cJSON *runtime_install_register_installed_loader(const runtime_install_run *run, const char *id, const char *version,
                                                 cJSON **refusal);

#endif
