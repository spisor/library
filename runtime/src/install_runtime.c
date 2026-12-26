#if !defined(_WIN32)
#define _POSIX_C_SOURCE 200809L
#endif

#include "install_runtime.h"
#include "allocation.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "active_set.h"
#include "boot_hint.h"
#include "install_run.h"
#include "boot_resolve.h"
#include "cache_folders.h"
#include "fetch_stoppable.h"
#include "refusal_json.h"
#include "catalog_semver.h"
#include "text_builder.h"
#include "directory_listing.h"
#include "directory_tree.h"
#include "prepared_undo.h"
#include "runtime/fetch.h"
#include "followed_entry.h"
#include "file_times.h"
#include "install_support.h"
#include "json_members.h"
#include "json_service.h"
#include "node_json_file.h"
#include "on_path.h"
#include "paths.h"
#include "platform_key.h"
#include "process_run.h"
#include "sha256_file.h"
#include "stopping.h"
#include "spisor/file.h"
#include "spisor/json_write.h"
#include "spisor/path.h"

#include "download/fetch.h"

#if defined(_WIN32)
#include <process.h>
#include <windows.h>

#include "windows_file.h"
#define current_process_id() _getpid()
#else
#include <sys/stat.h>
#include <unistd.h>
#define current_process_id() getpid()
#endif

#include "atomic.h"
#include "host_path.h"

#ifdef SPISOR_INSTALL_TEST_HOOKS
#include "install_hooks.h"
#endif

#define RUNTIME_NAME "node"
#define UNPACKED_MARKER ".unpacked"
#define RECORD_FILE "javascript.json"
#define DOWNLOAD_SECONDS 1800
#define TAR_MILLISECONDS 600000u
#define VERSION_MILLISECONDS 10000u
#define PIN_FIX                                                                                             \
    "install the ecosystem with a plugin whose language host starts on JavaScript and whose host.json carries " \
    "node {pinned, minimum, builds: {<platform>: {url, sha256}}}"
#define AGAIN_FIX "run install again; if it repeats, report the pinned archive"
#define CACHE_FIX "check that SPISOR_CACHE names a writable folder, then run install again"
#define STALE_STAGING_MILLISECONDS (24.0 * 3600000.0)
#define ZIP_ENDING ".zip"
#define TAR_GZ_ENDING ".tar.gz"

typedef struct runtime_build {
    const char *platform;
    const char *url;
    const char *sha256;
} runtime_build;

/**
 * The Node the installed items started on JavaScript pin: the host.json of one, which every member points into, the
 * pinned version, the minimum a PATH node must be, and the builds by platform.
 */
typedef struct node_pin {
    cJSON *manifest;
    const char *pinned;
    const char *minimum;
    const cJSON *builds;
} node_pin;

/** Where one unpacked runtime lives: its folder, the archive fetched into it, its marker and its executable. */
typedef struct runtime_layout {
    char *directory;
    char *archive;
    char *marker;
    char *executable;
} runtime_layout;

/**
 * One acquisition: the build chosen, what the call knows of the `servers` of its files or NULL, the folder it is published to and the staging folder it is built in. */
typedef struct acquisition {
    const char *version;
    runtime_build build;
    runtime_failing_servers *servers;
    int zip;
    char *archive_name;
    char *versions;
    char *stem;
    char *member;
    runtime_layout final;
    runtime_layout staged;
    int out_of_memory;
    download_cancel *stop;
} acquisition;

#ifdef SPISOR_INSTALL_TEST_HOOKS
static void (*publish_hook)(const char *staging) = NULL;

void runtime_install_before_publish(void (*hook)(const char *staging)) {
    publish_hook = hook;
}
#endif

static void before_publish(const acquisition *runtime) {
#ifdef SPISOR_INSTALL_TEST_HOOKS
    if (publish_hook != NULL) {
        publish_hook(runtime->staged.directory);
    }
#else
    (void)runtime;
#endif
}

/** Whether the pin names a build for platform, an archive url and its sha256, which it then sets in *build. */
static int build_for(const node_pin *pin, const char *platform, runtime_build *build) {
    const cJSON *named = cJSON_GetObjectItemCaseSensitive(pin->builds, platform);
    build->platform = platform;
    build->url = cJSON_GetStringValue(cJSON_GetObjectItemCaseSensitive(named, "url"));
    build->sha256 = cJSON_GetStringValue(cJSON_GetObjectItemCaseSensitive(named, "sha256"));
    return build->url != NULL && build->sha256 != NULL;
}

static int ends_with(const char *text, const char *ending) {
    size_t length = strlen(text);
    size_t ending_length = strlen(ending);
    return length >= ending_length && strcmp(text + length - ending_length, ending) == 0;
}

/**
 * Whether url is an https one, or any url the fetch reads while a test lets the transport take plain http.
 *
 * @implNote The shipped transport never takes plain http, so only a test aims an install at a local archive, as the
 * lookup by id does, and a shipped pin is https alone, as stage-bundle requires when it builds the pin.
 */
static int is_fetchable_pin(const char *url) {
    return strncmp(url, "https://", 8) == 0 || download_plain_http_is_allowed();
}

static cJSON *refused(const char *message, const char *subject, const char *fix) {
    const char *parts[2] = {message, subject};
    return spisor_refusal_json(parts, 2, fix);
}

/** Marks the acquisition out of memory: NULL, which with the mark is no success. */
static cJSON *ran_out(acquisition *runtime) {
    runtime->out_of_memory = 1;
    return NULL;
}

/** The refusal, or NULL with the acquisition marked out of memory when memory ran out building it. */
static cJSON *refusal_of(acquisition *runtime, cJSON *refusal) {
    return refusal != NULL ? refusal : ran_out(runtime);
}

static void discard_layout(runtime_layout *layout) {
    spisor_memory_release(layout->directory);
    spisor_memory_release(layout->archive);
    spisor_memory_release(layout->marker);
    spisor_memory_release(layout->executable);
}

static void discard(acquisition *runtime) {
    spisor_memory_release(runtime->versions);
    spisor_memory_release(runtime->archive_name);
    spisor_memory_release(runtime->stem);
    spisor_memory_release(runtime->member);
    discard_layout(&runtime->final);
    discard_layout(&runtime->staged);
}

/** Lays out the runtime in directory, which it takes. 1 on success. */
static int lay_out_in(const acquisition *runtime, char *directory, runtime_layout *layout) {
    layout->directory = directory;
    const char *archive_segments[2] = {directory, runtime->archive_name};
    const char *marker_segments[2] = {directory, UNPACKED_MARKER};
    const char *executable_segments[3] = {directory, runtime->stem, runtime->zip ? "node.exe" : "bin/node"};
    layout->archive = directory == NULL ? NULL : runtime_joined_segments(archive_segments, 2);
    layout->marker = directory == NULL ? NULL : runtime_joined_segments(marker_segments, 2);
    layout->executable = directory == NULL ? NULL : runtime_joined_segments(executable_segments, 3);
    return layout->archive != NULL && layout->marker != NULL && layout->executable != NULL;
}

static unsigned long next_acquisition_number(void) {
    static volatile long acquisitions = 0;
    return (unsigned long)runtime_atomic_increment(&acquisitions);
}

/**
 * @implNote Named by process and a number no other acquisition of this process takes, so two installs never build in
 * one folder.
 */
static char *staging_folder(const char *cache, const char *version, const char *platform) {
    char name[128];
    snprintf(name, sizeof name, ".%s-staging-%d-%lu", platform, (int)current_process_id(), next_acquisition_number());
    const char *segments[5] = {cache, "runtimes", RUNTIME_NAME, version, name};
    return runtime_joined_segments(segments, 5);
}

/**
 * The folder Node's archive of version for platform unpacks into, node-v<version>-<os>-<arch>, Node naming win32
 * win; NULL when memory runs out.
 *
 * @implNote Named from the pinned version, a plain x.y.z, and the platform key, never from the pinned url, which is
 * catalog data: a url ending in ..\..\x.zip or ...tar.gz would otherwise name a path outside the runtime's folder.
 */
static char *archive_stem(const char *version, const char *platform) {
    int windows = strncmp(platform, "win32-", strlen("win32-")) == 0;
    const char *parts[4] = {"node-v", version, windows ? "-win-" : "-", windows ? platform + strlen("win32-") : platform};
    return spisor_joined_text(parts, 4);
}

static int lay_out(acquisition *runtime, const char *cache, const char *platform) {
    runtime->stem = archive_stem(runtime->version, platform);
    const char *archive_parts[2] = {runtime->stem, runtime->zip ? ZIP_ENDING : TAR_GZ_ENDING};
    runtime->archive_name = runtime->stem == NULL ? NULL : spisor_joined_text(archive_parts, 2);
    const char *member_parts[2] = {runtime->stem, runtime->zip ? "/node.exe" : "/bin/node"};
    runtime->member = runtime->stem == NULL ? NULL : spisor_joined_text(member_parts, 2);
    const char *versions_segments[3] = {cache, "runtimes", RUNTIME_NAME};
    const char *directory_segments[5] = {cache, "runtimes", RUNTIME_NAME, runtime->version, platform};
    runtime->versions = runtime_joined_segments(versions_segments, 3);
    return runtime->member != NULL && runtime->archive_name != NULL && runtime->versions != NULL &&
           lay_out_in(runtime, runtime_joined_segments(directory_segments, 5), &runtime->final) &&
           lay_out_in(runtime, staging_folder(cache, runtime->version, platform), &runtime->staged);
}

/** Whether the executable's hash is the one `recorded` names, marking the acquisition when memory runs out. */
static int is_recorded_executable(acquisition *runtime, const char *recorded, const char *executable) {
    char actual[DOWNLOAD_SHA256_HEX_SIZE];
    spisor_status hashed = spisor_sha256_file(executable, actual);
    if (hashed == SPISOR_OUT_OF_MEMORY) {
        runtime->out_of_memory = 1;
    }
    return hashed == SPISOR_OK && strncmp(recorded, actual, DOWNLOAD_SHA256_HEX_SIZE - 1) == 0;
}

/**
 * Whether layout's marker names the pinned archive and its executable still has the hash the marker names; 0 with the
 * acquisition marked out of memory when memory ran out reading either.
 */
static int is_unpacked(acquisition *runtime, const runtime_layout *layout) {
    size_t length = 0;
    spisor_read_outcome outcome = SPISOR_READ_FAILED;
    uint8_t *bytes = spisor_read_file_reporting(layout->marker, &length, &outcome);
    char recorded[2 * DOWNLOAD_SHA256_HEX_SIZE + 2];
    int unpacked = bytes != NULL && length == 2 * (DOWNLOAD_SHA256_HEX_SIZE - 1) + 2;
    if (outcome == SPISOR_READ_OUT_OF_MEMORY) {
        runtime->out_of_memory = 1;
    }
    if (unpacked) {
        memcpy(recorded, bytes, length);
        recorded[length] = 0;
        unpacked = strncmp(recorded, runtime->build.sha256, DOWNLOAD_SHA256_HEX_SIZE - 1) == 0 &&
                   recorded[DOWNLOAD_SHA256_HEX_SIZE - 1] == '\n' &&
                   is_recorded_executable(runtime, recorded + DOWNLOAD_SHA256_HEX_SIZE, layout->executable);
    }
    spisor_memory_release(bytes);
    return unpacked;
}

/** Fetches the runtime's archive: 1 once stored, else 0 with *refusal set or the acquisition out of memory. */
static int fetched_archive(acquisition *runtime, cJSON **refusal) {
    const runtime_fetch_definition *fetch = runtime_fetch_definition_of();
    runtime_fetch_get_argument argument = SPISOR_INIT(runtime_fetch_get_argument);
    runtime_fetch_get_answer answer = SPISOR_INIT(runtime_fetch_get_answer);
    spisor_refusal fetch_refusal = SPISOR_INIT(spisor_refusal);
    argument.url = runtime->build.url;
    argument.destination = runtime->staged.archive;
    argument.sha256 = runtime->build.sha256;
    argument.timeout_seconds = DOWNLOAD_SECONDS;
    spisor_status status = runtime_fetch_one_of_many(&argument, runtime->stop, runtime->servers, &answer,
                                                     &fetch_refusal);
    *refusal = NULL;
    if (status == SPISOR_OUT_OF_MEMORY) {
        ran_out(runtime);
    } else if (status != SPISOR_OK) {
        *refusal = refusal_of(runtime, fetch_refusal.detail != NULL
                                           ? runtime_refusal_of(&fetch_refusal)
                                           : runtime_refusal("the runtime archive could not be fetched", AGAIN_FIX));
    }
    fetch->release_answer(fetch->context, &answer);
    fetch->release_refusal(fetch->context, &fetch_refusal);
    return status == SPISOR_OK;
}

/**
 * The OS's own tar: System32's bsdtar on Windows, /usr/bin/tar or /bin/tar elsewhere; NULL when there is none, or
 * with *out_of_memory set when memory ran out finding it.
 */
static char *system_tar(int *out_of_memory) {
#if defined(_WIN32)
    wchar_t folder[MAX_PATH];
    UINT length = GetSystemDirectoryW(folder, MAX_PATH);
    char narrow[4 * MAX_PATH];
    int written = length == 0 || length >= MAX_PATH
                      ? 0
                      : WideCharToMultiByte(CP_UTF8, 0, folder, (int)length, narrow, (int)sizeof narrow - 1, NULL,
                                            NULL);
    if (written <= 0) {
        return NULL;
    }
    narrow[written] = 0;
    const char *segments[2] = {narrow, "tar.exe"};
    char *tar = runtime_joined_segments(segments, 2);
#else
    int has_usr_tar = spisor_probe_file("/usr/bin/tar") == SPISOR_FILE_PRESENT;
    char *tar = spisor_copy_text(has_usr_tar ? "/usr/bin/tar" : "/bin/tar");
#endif
    spisor_file_presence presence = tar == NULL ? SPISOR_FILE_OUT_OF_MEMORY : spisor_probe_file(tar);
    *out_of_memory = presence == SPISOR_FILE_OUT_OF_MEMORY;
    if (presence != SPISOR_FILE_PRESENT) {
        spisor_memory_release(tar);
        return NULL;
    }
    return tar;
}

static cJSON *tar_arguments(const acquisition *runtime) {
    cJSON *arguments = cJSON_CreateArray();
    if (arguments == NULL || !runtime_install_add_text(arguments, runtime->zip ? "-xOf" : "-xzOf") ||
        !runtime_install_add_text(arguments, "-") || !runtime_install_add_text(arguments, runtime->member)) {
        cJSON_Delete(arguments);
        return NULL;
    }
    return arguments;
}

/** Makes the executable just unpacked runnable by its owner, as the archive's own mode would. */
static int mark_runnable(const char *executable) {
#if defined(_WIN32)
    (void)executable;
    return 1;
#else
    return chmod(executable, 0755) == 0;
#endif
}

static spisor_status make_executable_folder(const acquisition *runtime) {
    const char *segments[2] = {runtime->staged.executable, ".."};
    char *folder = spisor_path_join(RUNTIME_HOST_IS_WINDOWS, segments, 2);
    spisor_status made = folder == NULL ? SPISOR_OUT_OF_MEMORY : spisor_make_directories(folder);
    spisor_memory_release(folder);
    return made;
}

/** What an unpack that ran, or did not, left: NULL when the executable is runnable, else the refusal. */
static cJSON *unpacked_refusal(acquisition *runtime, spisor_status folder, int ran, const char *problem,
                               int exit_code) {
    if (folder == SPISOR_OUT_OF_MEMORY || (folder == SPISOR_OK && !ran && problem == NULL)) {
        return ran_out(runtime);
    }
    if (!ran) {
        return refusal_of(runtime, runtime_refusal(problem == NULL ? "the runtime archive could not be unpacked"
                                                                   : problem,
                                                   AGAIN_FIX));
    }
    spisor_file_presence presence = spisor_probe_file(runtime->staged.executable);
    if (presence == SPISOR_FILE_OUT_OF_MEMORY) {
        return ran_out(runtime);
    }
    if (exit_code != 0 || presence != SPISOR_FILE_PRESENT) {
        return refusal_of(runtime, refused("the runtime archive holds no ", runtime->member, AGAIN_FIX));
    }
    if (!mark_runnable(runtime->staged.executable)) {
        return refusal_of(runtime,
                          refused("the runtime could not be made runnable: ", runtime->staged.executable, CACHE_FIX));
    }
    return NULL;
}

/**
 * Unpacks only the executable from the staged archive with the OS's tar; NULL on success, else the refusal.
 *
 * @implNote tar reads the archive on its standard input and writes the executable on its standard output,
 * both opened here, so no cache path is ever an argument of tar (see runtime_run_between_files).
 */
static cJSON *unpack(acquisition *runtime) {
    int out_of_memory = 0;
    char *tar = system_tar(&out_of_memory);
    if (tar == NULL) {
        return out_of_memory ? ran_out(runtime)
                             : refusal_of(runtime, refused("this system has no tar to unpack ", runtime->staged.archive,
                                                           "install tar (bsdtar on Windows 10 1803 or later), then "
                                                           "run install again"));
    }
    cJSON *arguments = tar_arguments(runtime);
    int exit_code = -1;
    char *problem = NULL;
    spisor_status folder = arguments == NULL ? SPISOR_OUT_OF_MEMORY : make_executable_folder(runtime);
    int ran = folder == SPISOR_OK && runtime_run_between_files(tar, arguments, TAR_MILLISECONDS,
                                                               runtime->stop, runtime->staged.archive, runtime->staged.executable,
                                                               &exit_code, &problem);
    cJSON_Delete(arguments);
    spisor_memory_release(tar);
    cJSON *refusal = unpacked_refusal(runtime, folder, ran, problem, exit_code);
    spisor_memory_release(problem);
    return refusal;
}

/** Writes the marker naming the archive and the executable's hash: NULL once written, else the refusal. */
static cJSON *marker_refusal(acquisition *runtime) {
    char executable_hash[DOWNLOAD_SHA256_HEX_SIZE];
    char *text = NULL;
    spisor_status written = spisor_sha256_file(runtime->staged.executable, executable_hash);
    if (written == SPISOR_OK) {
        const char *parts[4] = {runtime->build.sha256, "\n", executable_hash, "\n"};
        text = spisor_joined_text(parts, 4);
        written = text == NULL ? SPISOR_OUT_OF_MEMORY
                               : spisor_replace_file(runtime->staged.marker, (const uint8_t *)text, strlen(text));
    }
    spisor_memory_release(text);
    if (written == SPISOR_OUT_OF_MEMORY) {
        return ran_out(runtime);
    }
    return written == SPISOR_OK
               ? NULL
               : refusal_of(runtime, refused("the runtime's marker could not be written: ", runtime->staged.marker,
                                             CACHE_FIX));
}

/** Fetches, unpacks and marks the runtime in the staging folder; NULL on success, else the refusal. */
static cJSON *build_staged(acquisition *runtime) {
    spisor_status made = runtime_remove_tree(runtime->staged.directory);
    if (made == SPISOR_OK) {
        made = spisor_make_directories(runtime->staged.directory);
    }
    if (made != SPISOR_OK) {
        return made == SPISOR_OUT_OF_MEMORY
                   ? ran_out(runtime)
                   : refusal_of(runtime, refused("the runtime's staging folder could not be made: ",
                                                 runtime->staged.directory, CACHE_FIX));
    }
    cJSON *refusal = NULL;
    if (!fetched_archive(runtime, &refusal)) {
        return refusal;
    }
    refusal = unpack(runtime);
    spisor_remove_file_in_place(runtime->staged.archive);
    return refusal != NULL || runtime->out_of_memory ? refusal : marker_refusal(runtime);
}

static int rename_directory(const char *from, const char *to) {
#if defined(_WIN32)
    return spisor_windows_move_directory(from, to);
#else
    return rename(from, to) == 0;
#endif
}

/**
 * Moves the staged runtime into its final folder; NULL on success, else the refusal.
 *
 * @implNote A rename onto a folder that exists fails, so of two installs acquiring at once the second
 * finds the first's intact runtime and accepts it; only a final folder that is not intact is removed
 * first. No lock is held: the staging folder is this process's alone.
 */
static cJSON *publish(acquisition *runtime) {
    if (rename_directory(runtime->staged.directory, runtime->final.directory) ||
        is_unpacked(runtime, &runtime->final) || runtime->out_of_memory) {
        return NULL;
    }
    if (runtime_remove_tree(runtime->final.directory) == SPISOR_OK &&
        (rename_directory(runtime->staged.directory, runtime->final.directory) ||
         is_unpacked(runtime, &runtime->final) || runtime->out_of_memory)) {
        return NULL;
    }
    return refusal_of(runtime, refused("the runtime could not be moved into place at ", runtime->final.directory,
                                       "close whatever runs the JavaScript runtime from the cache, then run install "
                                       "again"));
}

/**
 * Removes every staging folder of platform under the version folder untouched for a day, which a crashed
 * acquisition left; a younger one may be another install's, still building.
 */
static void sweep_stale_staging(const acquisition *runtime, const char *platform) {
    const char *segments[2] = {runtime->versions, runtime->version};
    char *version_folder = runtime_joined_segments(segments, 2);
    char prefix[96];
    snprintf(prefix, sizeof prefix, ".%s-staging-", platform);
    spisor_directory_listing listing;
    if (version_folder == NULL || spisor_list_directory(version_folder, &listing) != SPISOR_OK) {
        spisor_memory_release(version_folder);
        return;
    }
    double now = runtime_now_milliseconds();
    for (size_t index = 0; index < listing.count; index++) {
        const char *name = listing.entries[index].name;
        const char *entry_segments[2] = {version_folder, name};
        char *path = strncmp(name, prefix, strlen(prefix)) == 0 ? runtime_joined_segments(entry_segments, 2) : NULL;
        double newest = 0;
        if (path != NULL && runtime_newest_change(path, &newest) && now - newest > STALE_STAGING_MILLISECONDS) {
            runtime_remove_tree(path);
        }
        spisor_memory_release(path);
    }
    spisor_free_directory_listing(&listing);
    spisor_memory_release(version_folder);
}

/** @implNote A version still running holds its files, so one that cannot be removed waits for the next acquisition. */
static void remove_other_versions(const char *cache, const char *version) {
    const char *folder[3] = {cache, "runtimes", RUNTIME_NAME};
    char *versions = runtime_joined_segments(folder, 3);
    spisor_directory_listing listing;
    if (versions == NULL || spisor_list_directory(versions, &listing) != SPISOR_OK) {
        spisor_memory_release(versions);
        return;
    }
    for (size_t index = 0; index < listing.count; index++) {
        const char *segments[2] = {versions, listing.entries[index].name};
        char *path = strcmp(listing.entries[index].name, version) == 0 ? NULL : runtime_joined_segments(segments, 2);
        if (path != NULL) {
            runtime_remove_tree(path);
        }
        spisor_memory_release(path);
    }
    spisor_free_directory_listing(&listing);
    spisor_memory_release(versions);
}

static cJSON *answer_of(const char *version, const char *executable, int fetched, const char *source) {
    cJSON *answer = cJSON_CreateObject();
    if (answer == NULL || cJSON_AddStringToObject(answer, "name", RUNTIME_NAME) == NULL ||
        cJSON_AddStringToObject(answer, "version", version) == NULL ||
        cJSON_AddStringToObject(answer, "executable", executable) == NULL ||
        cJSON_AddBoolToObject(answer, "fetched", fetched) == NULL ||
        cJSON_AddStringToObject(answer, "source", source) == NULL) {
        cJSON_Delete(answer);
        return NULL;
    }
    return answer;
}

/** The fix for a platform the pin has no build for: another platform, or a PATH node of its minimum; NULL when out of memory. */
static char *unpinned_fix(const node_pin *pin) {
    const char *parts[3] = {"install on a platform the installed hosts pin a Node build for, or put Node ",
                            pin->minimum, " or newer on the PATH"};
    return spisor_joined_text(parts, 3);
}

static cJSON *unpinned_refusal(const node_pin *pin, const char *message, const char *subject) {
    char *fix = unpinned_fix(pin);
    const char *parts[4] = {RUNTIME_NAME " ", pin->pinned, message, subject};
    cJSON *refusal = fix == NULL ? NULL : spisor_refusal_json(parts, 4, fix);
    spisor_memory_release(fix);
    return refusal;
}

static cJSON *acquire_pinned(const node_pin *pin, const char *cache, const char *platform, download_cancel *stop,
                             runtime_failing_servers *servers, cJSON **refusal) {
    acquisition runtime;
    memset(&runtime, 0, sizeof runtime);
    runtime.version = pin->pinned;
    runtime.stop = stop;
    runtime.servers = servers;
    if (!build_for(pin, platform, &runtime.build)) {
        *refusal = unpinned_refusal(pin, " has no pinned build for ", platform);
        return NULL;
    }
    runtime.zip = ends_with(runtime.build.url, ZIP_ENDING);
    if (!runtime.zip && !ends_with(runtime.build.url, TAR_GZ_ENDING)) {
        *refusal = unpinned_refusal(pin, " is pinned to an archive that is neither a .zip nor a .tar.gz: ",
                                    runtime.build.url);
        return NULL;
    }
    if (!is_fetchable_pin(runtime.build.url)) {
        *refusal = unpinned_refusal(pin, " is pinned to an archive at a url which is not an https url: ",
                                    runtime.build.url);
        return NULL;
    }
    cJSON *answer = NULL;
    if (lay_out(&runtime, cache, platform)) {
        sweep_stale_staging(&runtime, platform);
        int unpacked = is_unpacked(&runtime, &runtime.final);
        *refusal = unpacked || runtime.out_of_memory ? NULL : build_staged(&runtime);
        if (!unpacked && *refusal == NULL && !runtime.out_of_memory) {
            before_publish(&runtime);
            *refusal = publish(&runtime);
        }
        runtime_remove_tree(runtime.staged.directory);
        if (runtime_is_stopped(stop)) {
            runtime_cache_remove_empty_folders(cache, runtime.final.directory);
        }
        int acquired = *refusal == NULL && !runtime.out_of_memory;
        answer = acquired ? answer_of(runtime.version, runtime.final.executable, !unpacked, "acquired") : NULL;
    }
    discard(&runtime);
    return answer;
}

static char *trimmed(const char *text) {
    while (*text == ' ' || *text == '\t' || *text == '\r' || *text == '\n') {
        text++;
    }
    size_t length = strlen(text);
    while (length > 0 && (text[length - 1] == ' ' || text[length - 1] == '\t' || text[length - 1] == '\r' ||
                          text[length - 1] == '\n')) {
        length--;
    }
    return spisor_copy_bytes(text, length);
}

/**
 * The version the node at executable reports, run once with a bounded wait; NULL when it reports none, or, with
 * *out_of_memory set, when memory ran out.
 */
static char *reported_version(const char *executable, download_cancel *stop, int *out_of_memory) {
    cJSON *arguments = cJSON_CreateArray();
    char *output = NULL;
    char *problem = NULL;
    int exit_code = -1;
    int built = arguments != NULL && runtime_install_add_text(arguments, "-p") &&
                runtime_install_add_text(arguments, "process.versions.node");
    int ran = built && runtime_run_to_exit(executable, arguments, VERSION_MILLISECONDS, stop, &exit_code, &output, &problem);
    char *version = ran && exit_code == 0 ? trimmed(output) : NULL;
    *out_of_memory = !built || (!ran && problem == NULL) || (ran && exit_code == 0 && version == NULL);
    spisor_memory_release(problem);
    spisor_memory_release(output);
    cJSON_Delete(arguments);
    return version;
}

/**
 * A compatible node on the PATH of environment, which is preferred to acquiring one; NULL when
 * there is none, its version cannot be read, or it ranks below minimum by semver, so a prerelease or nightly of the
 * minimum itself is refused, and NULL with *out_of_memory set when memory ran out finding or probing it, so a missing
 * node is never assumed.
 *
 * @implNote Found by detect's PATH rules and run once, only here at install, never by detection.
 */
static cJSON *runtime_on_path(const cJSON *environment, const char *minimum, download_cancel *stop, int *out_of_memory) {
    char *executable = NULL;
    spisor_on_path_status found = environment == NULL ? SPISOR_ON_PATH_ABSENT
                                                       : spisor_find_on_path(RUNTIME_HOST_IS_WINDOWS, RUNTIME_NAME,
                                                                              environment, &executable);
    *out_of_memory = found == SPISOR_ON_PATH_OUT_OF_MEMORY;
    char *version = executable == NULL ? NULL : reported_version(executable, stop, out_of_memory);
    int compatible = version != NULL && runtime_catalog_compare_versions(version, minimum) >= 0;
    cJSON *answer = compatible ? answer_of(version, executable, 0, "path") : NULL;
    *out_of_memory = *out_of_memory || (compatible && answer == NULL);
    spisor_memory_release(version);
    spisor_memory_release(executable);
    return answer;
}

/**
 * Records the runtime answered as the one every host started on JavaScript runs with; 1 on success, and 0 with
 * *out_of_memory set when memory ran out.
 */
static int record_runtime(const char *cache, const cJSON *answer, int *out_of_memory) {
    const char *folder_segments[2] = {cache, "runtimes"};
    const char *file_segments[3] = {cache, "runtimes", RECORD_FILE};
    char *folder = runtime_joined_segments(folder_segments, 2);
    char *file = runtime_joined_segments(file_segments, 3);
    char *pretty = spisor_json_stringify_pretty(answer);
    const char *parts[2] = {pretty, "\n"};
    char *text = pretty == NULL ? NULL : spisor_joined_text(parts, 2);
    spisor_status recorded = folder == NULL || file == NULL || text == NULL ? SPISOR_OUT_OF_MEMORY
                                                                             : spisor_make_directories(folder);
    if (recorded == SPISOR_OK) {
        recorded = spisor_replace_file(file, (const uint8_t *)text, strlen(text));
    }
    *out_of_memory = recorded == SPISOR_OUT_OF_MEMORY;
    spisor_memory_release(text);
    spisor_memory_release(pretty);
    spisor_memory_release(file);
    spisor_memory_release(folder);
    return recorded == SPISOR_OK;
}

/**
 * The host.json of host_id at version, NULL when version is or it cannot be read; NULL with *refusal set when the
 * version names no bundle folder inside the cache, or with *out_of_memory set.
 */
static cJSON *hinted_manifest(const char *cache, const char *host_id, const char *version, int *out_of_memory,
                              cJSON **refusal) {
    char *directory = version == NULL ? NULL : runtime_bundle_version_directory(cache, host_id, version, refusal);
    const char *segments[2] = {directory, "host.json"};
    char *path = directory == NULL ? NULL : runtime_joined_segments(segments, 2);
    cJSON *manifest = path == NULL ? NULL : runtime_read_node_json(path, out_of_memory);
    *out_of_memory = *out_of_memory || (version != NULL && directory == NULL && *refusal == NULL) ||
                     (directory != NULL && path == NULL);
    spisor_memory_release(path);
    spisor_memory_release(directory);
    return manifest;
}

/** Whether manifest, a host.json, is one of an item started on JavaScript that carries a Node pin. */
static int pins_node(const cJSON *manifest) {
    const char *runtime = cJSON_GetStringValue(cJSON_GetObjectItemCaseSensitive(manifest, "runtime"));
    return runtime != NULL && strcmp(runtime, "javascript") == 0 &&
           cJSON_GetObjectItemCaseSensitive(manifest, "node") != NULL;
}

static const char *pinned_of(const cJSON *manifest) {
    return cJSON_GetStringValue(cJSON_GetObjectItemCaseSensitive(cJSON_GetObjectItemCaseSensitive(manifest, "node"),
                                                                 "pinned"));
}

/** A refusal of two items pinning different Nodes, naming both and their pins; NULL when memory runs out. */
static cJSON *disagreeing_refusal(const char *first, const cJSON *first_manifest, const char *second,
                                  const cJSON *second_manifest) {
    const char *first_pin = pinned_of(first_manifest);
    const char *second_pin = pinned_of(second_manifest);
    const char *parts[8] = {first, " pins Node ", first_pin == NULL ? "(none)" : first_pin, " and ", second,
                            " pins Node ", second_pin == NULL ? "(none)" : second_pin,
                            ", and every host started on JavaScript runs on one Node"};
    const char *fix_parts[5] = {"install versions of ", first, " and ", second, " that pin the same Node"};
    char *fix = spisor_joined_text(fix_parts, 5);
    cJSON *refusal = fix == NULL ? NULL : spisor_refusal_json(parts, 8, fix);
    spisor_memory_release(fix);
    return refusal;
}

/** Whether two pins name the same Node: the same pinned version, minimum and builds. */
static int same_pin(const cJSON *first, const cJSON *second) {
    return cJSON_Compare(cJSON_GetObjectItemCaseSensitive(first, "node"),
                         cJSON_GetObjectItemCaseSensitive(second, "node"), 1);
}

/** Takes the pin of host_id's manifest, the first one found, refusing one that pins another Node than it does. */
static void take_pin(const char *cache, const char *host_id, const char *version, cJSON **chosen, char **id,
                     int *out_of_memory, cJSON **refusal) {
    cJSON *manifest = hinted_manifest(cache, host_id, version, out_of_memory, refusal);
    if (pins_node(manifest) && *chosen != NULL && !same_pin(*chosen, manifest)) {
        *refusal = disagreeing_refusal(*id, *chosen, host_id, manifest);
        *out_of_memory = *refusal == NULL;
    } else if (pins_node(manifest) && *chosen == NULL) {
        *chosen = manifest;
        manifest = NULL;
        *id = spisor_copy_text(host_id);
        *out_of_memory = *id == NULL;
    }
    cJSON_Delete(manifest);
}

/**
 * The host.json carrying the Node pin, that of every hinted item started on JavaScript that carries one, and in *id
 * that item's id; NULL with *refusal set when none does or two pin different Nodes, or with it NULL when memory runs
 * out.
 */
static cJSON *pinning_manifest(const cJSON *set, const char *cache, char **id, cJSON **refusal) {
    int out_of_memory = 0;
    cJSON *chosen = NULL;
    *id = NULL;
    take_pin(cache, RUNTIME_ECOSYSTEM_HOST_ID, runtime_json_text(set, "host"), &chosen, id, &out_of_memory, refusal);
    const cJSON *host;
    cJSON_ArrayForEach(host, cJSON_GetObjectItemCaseSensitive(set, "hosts")) {
        if (!out_of_memory && *refusal == NULL) {
            take_pin(cache, host->string, runtime_json_text(host, "host"), &chosen, id, &out_of_memory, refusal);
        }
    }
    if (!out_of_memory && *refusal == NULL && chosen == NULL) {
        *refusal = runtime_refusal("no installed item started on JavaScript carries a Node pin in its host.json",
                                   PIN_FIX);
    }
    if (out_of_memory || *refusal != NULL) {
        cJSON_Delete(chosen);
        chosen = NULL;
        spisor_memory_release(*id);
        *id = NULL;
    }
    return chosen;
}

/** Reads the Node pin into *pin: NULL, else the refusal, or NULL with *out_of_memory set when memory ran out. */
static cJSON *read_pin(const cJSON *set, const char *cache, node_pin *pin, int *out_of_memory) {
    cJSON *refusal = NULL;
    char *id = NULL;
    memset(pin, 0, sizeof *pin);
    pin->manifest = pinning_manifest(set, cache, &id, &refusal);
    const cJSON *node = cJSON_GetObjectItemCaseSensitive(pin->manifest, "node");
    pin->pinned = cJSON_GetStringValue(cJSON_GetObjectItemCaseSensitive(node, "pinned"));
    pin->minimum = cJSON_GetStringValue(cJSON_GetObjectItemCaseSensitive(node, "minimum"));
    pin->builds = cJSON_GetObjectItemCaseSensitive(node, "builds");
    *out_of_memory = pin->manifest == NULL && refusal == NULL;
    if (pin->manifest != NULL &&
        (!runtime_catalog_is_plain_version(pin->pinned) || !runtime_catalog_is_plain_version(pin->minimum) ||
         !cJSON_IsObject(pin->builds))) {
        refusal = refused("the Node pin is not {pinned, minimum, builds}, pinned and minimum each a version such as "
                          "22.18.0, in the host.json of ", id, PIN_FIX);
        *out_of_memory = refusal == NULL;
    }
    spisor_memory_release(id);
    return refusal;
}

cJSON *runtime_find_javascript(const cJSON *set, const char *cache, const char *platform, const cJSON *environment,
                               download_cancel *stop, runtime_failing_servers *servers, cJSON **refusal) {
    int this_machine = strcmp(platform, runtime_platform_key()) == 0;
    int out_of_memory = 0;
    node_pin pin;
    *refusal = read_pin(set, cache, &pin, &out_of_memory);
    if (*refusal != NULL || out_of_memory) {
        cJSON_Delete(pin.manifest);
        return NULL;
    }
    cJSON *answer = this_machine ? runtime_on_path(environment, pin.minimum, stop, &out_of_memory) : NULL;
    if (out_of_memory) {
        cJSON_Delete(pin.manifest);
        return NULL;
    }
    if (answer == NULL) {
        answer = acquire_pinned(&pin, cache, platform, stop, servers, refusal);
    }
    cJSON_Delete(pin.manifest);
    return answer;
}

int runtime_use_javascript(const char *cache, const cJSON *found, cJSON **refusal) {
    int out_of_memory = 0;
    *refusal = NULL;
    if (!record_runtime(cache, found, &out_of_memory)) {
        *refusal = out_of_memory ? NULL
                                 : refused("the JavaScript runtime could not be recorded under ", cache, CACHE_FIX);
        return 0;
    }
    const char *source = runtime_json_text(found, "source");
    if (source != NULL && strcmp(source, "acquired") == 0) {
        remove_other_versions(cache, runtime_json_text(found, "version"));
    }
    return 1;
}

/** Finds the runtime the set in use pins and has every host run with it. */
static cJSON *acquire_javascript(const char *cache, const char *platform, const cJSON *environment, cJSON **refusal) {
    int out_of_memory = 0;
    cJSON *set = runtime_read_active_set(cache, &out_of_memory);
    cJSON *found = out_of_memory ? NULL
                                 : runtime_find_javascript(set, cache, platform, environment, NULL, NULL, refusal);
    cJSON_Delete(set);
    if (found != NULL && !runtime_use_javascript(cache, found, refusal)) {
        cJSON_Delete(found);
        found = NULL;
    }
    return found;
}

/** The executable recorded under cache, NULL when none is, and NULL with *out_of_memory set when memory runs out. */
static char *recorded_executable(const char *cache, int *out_of_memory) {
    const char *segments[3] = {cache, "runtimes", RECORD_FILE};
    char *record = runtime_joined_segments(segments, 3);
    *out_of_memory = record == NULL;
    cJSON *recorded = record == NULL ? NULL : runtime_read_node_json(record, out_of_memory);
    const char *executable = cJSON_GetStringValue(cJSON_GetObjectItemCaseSensitive(recorded, "executable"));
    int out_of_memory_asking = 0;
    int followed = executable != NULL && spisor_is_followed_file(executable, 0, &out_of_memory_asking);
    char *copy = followed ? spisor_copy_text(executable) : NULL;
    *out_of_memory = *out_of_memory || out_of_memory_asking || (followed && copy == NULL);
    cJSON_Delete(recorded);
    spisor_memory_release(record);
    return copy;
}

char *runtime_javascript_executable(const char *cache, const cJSON *environment, cJSON **refusal) {
    int out_of_memory;
    char *executable = recorded_executable(cache, &out_of_memory);
    if (executable != NULL || out_of_memory) {
        return executable;
    }
    cJSON *acquired = acquire_javascript(cache, runtime_platform_key(), environment, refusal);
    const char *found = cJSON_GetStringValue(cJSON_GetObjectItemCaseSensitive(acquired, "executable"));
    executable = found == NULL ? NULL : spisor_copy_text(found);
    if (acquired != NULL && found == NULL) {
        *refusal = refused("the JavaScript runtime acquired again could not be read back under ", cache, CACHE_FIX);
    }
    cJSON_Delete(acquired);
    return executable;
}

cJSON *runtime_install_runtime(const char *cache, const char *platform, const cJSON *environment, cJSON **refusal) {
    *refusal = NULL;
    if (cache == NULL || !spisor_path_is_absolute(RUNTIME_HOST_IS_WINDOWS, cache) || !cJSON_IsObject(environment) ||
        (platform != NULL && !runtime_is_platform_key(platform))) {
        *refusal = runtime_refusal("the call carries no usable cache, environment or platform",
                                   "pass the cache as an absolute directory, the environment as {<name>: <value>} "
                                   "and the platform, when given, as <os>-<arch>");
        return NULL;
    }
    return acquire_javascript(cache, platform == NULL ? runtime_platform_key() : platform, environment, refusal);
}
