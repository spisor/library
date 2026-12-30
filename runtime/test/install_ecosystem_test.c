#include "install_fixture.h"
#include "directory_listing.h"

#include "cache_sweep.h"
#include "spisor/allocation.h"
#include "hooks.h"
#include "recorded_hints.h"

#if !defined(_WIN32)
#include <sys/stat.h>
#include <sys/wait.h>
#endif

#include "boot.h"
#include "boot_hint.h"
#include "hint_fixture.h"
#include "cache.h"
#include "catalog_state.h"
#include "catalog_time.h"
#include "child_process.h"
#include "host_references.h"
#include "hosts.h"
#include "hosts_call.h"
#include "install_hooks.h"
#include "install_support.h"
#include "process_alive.h"
#include "process_run.h"
#include "registry.h"
#include "tree_snapshot.h"

#define PLUGINS "[\"announcer\", \"viewer\"]"

/** The catalog of the ecosystem tests: the foundation and two native plugins, plus a plugin built for another platform. */
static void list_ecosystem(install_base *base) {
    list_foundation(base);
    list_plugin(base, "announcer", "1.0.0", "fixture-one");
    list_plugin(base, "viewer", "1.0.0", "fixture-one");
    list_foreign_plugin(base, "rival", "1.0.0");
    write_catalog(base);
}

static cJSON *install_defaults(const install_base *base, const char *extra_json) {
    char argument[512];
    snprintf(argument, sizeof argument, "{\"defaults\": " PLUGINS "%s%s}", extra_json[0] == 0 ? "" : ", ", extra_json);
    return expect_report(install_with(base, argument, NULL), "install");
}

static void expect_member(const cJSON *tree, const char *slashed, const char *expected_json, const char *label) {
    expect_json(value_at(tree, slashed), expected_json, label);
}

static void installs_the_host_the_runtime_and_the_defaults_and_records_them(void) {
    install_base base;
    start_install_base(&base, "ecosystem", "first");
    list_ecosystem(&base);
    cJSON *report = install_defaults(&base, "");
    expect_installed_ids(report, "[\"announcer\",\"fixture-one-host\",\"forebay-library\",\"runtime\",\"spisor-host\",\"viewer\"]", "installed");
    expect_member(report, "cached", "[]", "cached");
    expect_member(report, "unavailable", "[]", "unavailable");
    expect_member(report, "enabled", "[\"announcer\",\"viewer\"]", "enabled");
    CHECK(cJSON_GetObjectItemCaseSensitive(report, "javascript") == NULL);
    char library[256];
    snprintf(library, sizeof library, "libraries/runtime/0.1.0/%s/library.bin", runtime_platform_key());
    CHECK(exists_in(base.cache, library) && exists_in(base.cache, "bundles/spisor-host/1.0.0/host.json"));
    cJSON *settings = ecosystem_settings(&base, 1, 1);
    expect_member(settings, "plugins", "{\"announcer\":{\"enabled\":true},\"viewer\":{\"enabled\":true}}", "plugins");
    char *index = index_path_of(&base);
    cJSON *source = cJSON_CreateObject();
    cJSON_AddStringToObject(source, "kind", "local");
    cJSON_AddStringToObject(source, "path", index);
    char *source_json = cJSON_PrintUnformatted(source);
    char expected[2048];
    snprintf(expected, sizeof expected, "{\"sources\":[%s]}", source_json);
    expect_member(settings, "catalog", expected, "catalog sources");
    cJSON *references = json_in(base.state, "bundles/spisor-host.json");
    expect_member(references, "run",
                  "{\"spisor-host\":\"1.0.0\",\"runtime\":\"0.1.0\",\"announcer\":\"1.0.0\",\"viewer\":\"1.0.0\",\"forebay-library\":\"0.1.2\",\"fixture-one-host\":\"1.0.0\"}", "run");
    cJSON *hint = recorded_hint(base.cache, "spisor-host");
    cJSON *versions = hinted_versions(hint);
    expect_json(versions, "{\"libraries\":{\"runtime\":\"0.1.0\"},\"host\":\"1.0.0\"}", "boot hint");
    cJSON_Delete(versions);
    cJSON_Delete(hint);
    cJSON_Delete(references);
    cJSON_free(source_json);
    cJSON_Delete(source);
    spisor_memory_release(index);
    cJSON_Delete(settings);
    cJSON_Delete(report);
    finish_install_base(&base);
}

/** The file name a C library binary carries on this machine's platform. */
static const char *runtime_binary_name(void) {
    const char *platform = runtime_platform_key();
    if (strncmp(platform, "win32-", 6) == 0) {
        return "runtime.dll";
    }
    return strncmp(platform, "darwin-", 7) == 0 ? "libruntime.dylib" : "libruntime.so";
}

/** The runtime library as a C library ships: its library.json declaration and one binary, for this platform. */
static void list_declared_runtime(install_base *base) {
    cJSON *item = catalog_item(base, "runtime", "library", NULL, "0.1.0");
    list_file(base, item, "runtime", "0.1.0", RUNTIME_LIBRARY_DECLARATION, "{\"id\": \"runtime\"}", 1);
    cJSON *files = cJSON_GetObjectItemCaseSensitive(
        cJSON_GetObjectItemCaseSensitive(value_at(item, "versions/0.1.0/platforms"), runtime_platform_key()), "files");
    cJSON_AddItemToObject(files, runtime_binary_name(),
                          served_reference(base, "runtime", "0.1.0", runtime_binary_name(), "binary"));
}

static void records_the_binary_of_a_declared_c_library_in_the_boot_hint(void) {
    install_base base;
    start_install_base(&base, "ecosystem", "declared");
    list_host(&base, "spisor-host", "1.0.0", "native", NULL);
    list_declared_runtime(&base);
    list_plugin(&base, "announcer", "1.0.0", "fixture-one");
    list_plugin(&base, "viewer", "1.0.0", "fixture-one");
    write_catalog(&base);
    cJSON_Delete(install_defaults(&base, ""));
    cJSON *hint = recorded_hint(base.cache, "spisor-host");
    const char *directory = text_at(value_at(hint, "libraries/runtime"), "directory");
    const char *binary = text_at(value_at(hint, "libraries/runtime"), "binary");
    char *expected = directory == NULL ? NULL : runtime_joined(directory, runtime_binary_name());
    check_text(binary, expected, "the hint names the declared library's binary");
    CHECK(binary != NULL && spisor_probe_file(binary) == SPISOR_FILE_PRESENT);
    spisor_memory_release(expected);
    cJSON_Delete(hint);
    finish_install_base(&base);
}

static void reports_everything_cached_on_a_second_run(void) {
    install_base base;
    start_install_base(&base, "ecosystem", "second");
    list_ecosystem(&base);
    cJSON_Delete(install_defaults(&base, ""));
    cJSON *report = install_defaults(&base, "");
    expect_member(report, "installed", "[]", "nothing fetched");
    expect_member(report, "enabled", "[]", "nothing enabled");
    expect_member(report, "cached", "[\"spisor-host@1.0.0\",\"runtime@0.1.0\",\"announcer@1.0.0\",\"viewer@1.0.0\",\"forebay-library@0.1.2\",\"fixture-one-host@1.0.0\"]",
                  "all cached");
    cJSON_Delete(report);
    finish_install_base(&base);
}

static void leaves_a_plugin_the_user_disabled_disabled(void) {
    install_base base;
    start_install_base(&base, "ecosystem", "disabled");
    list_ecosystem(&base);
    cJSON_Delete(install_defaults(&base, ""));
    set_portable(&base, "plugins.announcer.enabled", cJSON_CreateFalse());
    cJSON *report = install_defaults(&base, "");
    expect_member(report, "enabled", "[]", "nothing enabled");
    cJSON *settings = ecosystem_settings(&base, 1, 1);
    expect_member(settings, "plugins", "{\"announcer\":{\"enabled\":false},\"viewer\":{\"enabled\":true}}", "still disabled");
    cJSON_Delete(settings);
    cJSON_Delete(report);
    finish_install_base(&base);
}

static void reports_an_item_with_no_build_for_this_platform_and_installs_the_rest(void) {
    install_base base;
    start_install_base(&base, "ecosystem", "foreign");
    list_ecosystem(&base);
    cJSON *report = expect_report(install_with(&base, "{\"defaults\": [\"announcer\", \"viewer\", \"rival\"]}", NULL), "foreign");
    expect_installed_ids(report, "[\"announcer\",\"fixture-one-host\",\"forebay-library\",\"runtime\",\"spisor-host\",\"viewer\"]", "rest installed");
    const cJSON *unavailable = cJSON_GetObjectItemCaseSensitive(report, "unavailable");
    CHECK(cJSON_GetArraySize(unavailable) == 1);
    char expected[128];
    snprintf(expected, sizeof expected, "not built for %s", runtime_platform_key());
    const cJSON *row = cJSON_GetArrayItem(unavailable, 0);
    check_text(text_at(row, "id"), "rival", "unavailable id");
    check_text(text_at(row, "message"), expected, "unavailable message");
    CHECK(text_at(row, "fix") != NULL && text_at(row, "fix")[0] != 0);
    cJSON *settings = ecosystem_settings(&base, 1, 1);
    expect_member(settings, "plugins", "{\"announcer\":{\"enabled\":true},\"viewer\":{\"enabled\":true}}", "rival not enabled");
    cJSON_Delete(settings);
    cJSON_Delete(report);
    finish_install_base(&base);
}

static void honours_a_pin_on_the_runtime_and_records_it_for_the_next_start(void) {
    install_base base;
    start_install_base(&base, "ecosystem", "pin");
    list_library(&base, "runtime", "0.0.9");
    list_ecosystem(&base);
    cJSON_Delete(install_defaults(&base, ""));
    set_portable(&base, "plugins.runtime.pin", cJSON_CreateString("0.0.9"));
    cJSON *report = install_defaults(&base, "");
    expect_member(report, "installed", "[{\"id\":\"runtime\",\"version\":\"0.0.9\"}]", "pinned runtime");
    cJSON *hint = recorded_hint(base.cache, "spisor-host");
    cJSON *versions = hinted_versions(hint);
    expect_member(versions, "libraries", "{\"runtime\":\"0.0.9\"}", "hinted runtime");
    cJSON_Delete(versions);
    cJSON_Delete(hint);
    cJSON_Delete(report);
    finish_install_base(&base);
}

static void installs_and_enables_a_plugin_asked_for_by_name(void) {
    install_base base;
    start_install_base(&base, "ecosystem", "requested");
    list_ecosystem(&base);
    cJSON_Delete(expect_report(install_with(&base, "{\"defaults\": [\"viewer\"]}", NULL), "viewer"));
    cJSON *report = expect_report(install_with(&base, "{\"requested\": [\"announcer\"]}", NULL), "requested");
    expect_member(report, "installed", "[{\"id\":\"announcer\",\"version\":\"1.0.0\"}]", "requested installed");
    expect_member(report, "enabled", "[\"announcer\"]", "requested enabled");
    cJSON *settings = ecosystem_settings(&base, 1, 1);
    expect_member(settings, "plugins", "{\"viewer\":{\"enabled\":true},\"announcer\":{\"enabled\":true}}",
                  "both enabled");
    cJSON_Delete(settings);
    cJSON_Delete(report);
    finish_install_base(&base);
}

static void enables_a_plugin_asked_for_by_name_even_when_the_user_turned_it_off(void) {
    install_base base;
    start_install_base(&base, "ecosystem", "requested-off");
    list_ecosystem(&base);
    cJSON_Delete(install_defaults(&base, ""));
    set_portable(&base, "plugins.announcer.enabled", cJSON_CreateFalse());
    cJSON *report = expect_report(install_with(&base, "{\"requested\": [\"announcer\"]}", NULL), "requested off");
    expect_member(report, "enabled", "[\"announcer\"]", "enabled again");
    cJSON *settings = ecosystem_settings(&base, 1, 1);
    expect_member(settings, "plugins", "{\"announcer\":{\"enabled\":true},\"viewer\":{\"enabled\":true}}", "turned on");
    cJSON_Delete(settings);
    cJSON_Delete(report);
    finish_install_base(&base);
}

static void keeps_the_versions_the_host_scheduled_for_its_next_start(void) {
    install_base base;
    start_install_base(&base, "ecosystem", "next");
    list_ecosystem(&base);
    write_in(base.state, "bundles/spisor-host.json", "{\"run\": {}, \"next\": {\"viewer\": \"2.0.0\"}}");
    cJSON_Delete(install_defaults(&base, ""));
    cJSON *references = json_in(base.state, "bundles/spisor-host.json");
    expect_member(references, "next", "{\"viewer\":\"2.0.0\"}", "next kept");
    cJSON_Delete(references);
    finish_install_base(&base);
}

/** It moves on with the hosts it is written for, so that enabling it again needs no install. */
static void keeps_a_disabled_plugin_in_the_set(void) {
    install_base base;
    start_install_base(&base, "ecosystem", "run-replaced");
    list_ecosystem(&base);
    cJSON_Delete(install_defaults(&base, ""));
    set_portable(&base, "plugins.viewer.enabled", cJSON_CreateFalse());
    cJSON_Delete(install_defaults(&base, ""));
    cJSON *references = json_in(base.state, "bundles/spisor-host.json");
    expect_member(references, "run",
                  "{\"spisor-host\":\"1.0.0\",\"runtime\":\"0.1.0\",\"announcer\":\"1.0.0\",\"viewer\":\"1.0.0\","
                  "\"forebay-library\":\"0.1.2\",\"fixture-one-host\":\"1.0.0\"}",
                  "a disabled plugin stays in run");
    cJSON_Delete(references);
    finish_install_base(&base);
}

static void records_a_local_source_in_the_application_layer_never_the_portable_one(void) {
    install_base base;
    start_install_base(&base, "ecosystem", "local-layer");
    list_ecosystem(&base);
    cJSON_Delete(install_defaults(&base, ""));
    cJSON *application = ecosystem_settings(&base, 1, 0);
    cJSON *portable = ecosystem_settings(&base, 0, 1);
    CHECK(cJSON_GetArraySize(value_at(application, "catalog/sources")) == 1);
    CHECK(value_at(portable, "catalog") == NULL);
    cJSON_Delete(portable);
    cJSON_Delete(application);
    finish_install_base(&base);
}

static void expect_sources(const install_base *base, const char *first, const char *second, const char *label) {
    cJSON *settings = ecosystem_settings(base, 1, 1);
    const cJSON *sources = value_at(settings, "catalog/sources");
    CHECK(cJSON_GetArraySize(sources) == 2);
    check_text(text_at(cJSON_GetArrayItem(sources, 0), "path"), first, label);
    check_text(text_at(cJSON_GetArrayItem(sources, 1), "path"), second, label);
    cJSON_Delete(settings);
}

static void puts_the_source_installed_from_first_and_keeps_the_others(void) {
    install_base base;
    start_install_base(&base, "ecosystem", "append");
    list_ecosystem(&base);
    cJSON_Delete(install_defaults(&base, ""));
    write_catalog_of(&base, "second.json");
    char *second = runtime_joined(base.catalog, "second.json");
    char argument[2048];
    cJSON *quoted = cJSON_CreateString(second);
    char *second_json = cJSON_PrintUnformatted(quoted);
    snprintf(argument, sizeof argument, "{\"sources\": [{\"kind\": \"local\", \"path\": %s}]}", second_json);
    cJSON_Delete(expect_report(install_with(&base, argument, NULL), "second source"));
    char *first = index_path_of(&base);
    expect_sources(&base, second, first, "after the second source");
    cJSON_Delete(install_defaults(&base, ""));
    expect_sources(&base, first, second, "after the first source again");
    spisor_memory_release(first);
    cJSON_free(second_json);
    cJSON_Delete(quoted);
    spisor_memory_release(second);
    finish_install_base(&base);
}

static void expect_refused(catalog_answer answer, const char *part, const char *label) {
    const char *message = text_at(answer.tree, "message");
    if (answer.status != SPISOR_REFUSED || message == NULL || strstr(message, part) == NULL) {
        fprintf(stderr, "%s: expected a refusal saying \"%s\", got status %d and %s\n", label, part, (int)answer.status,
                message == NULL ? "no message" : message);
        check_failures++;
    }
    cJSON_Delete(answer.tree);
}

/** The ecosystem at the versions list_ecosystem lists, then the foundation listed at newer ones. */
static void install_and_list_newer(install_base *base) {
    list_ecosystem(base);
    cJSON_Delete(install_defaults(base, ""));
    list_host(base, "spisor-host", "1.1.0", "native", NULL);
    list_library(base, "runtime", "0.2.0");
    write_catalog(base);
}

static void expect_hint(const install_base *base, const char *host, const char *expected, const char *label) {
    cJSON *hint = recorded_hint(base->cache, host);
    cJSON *versions = hinted_versions(hint);
    expect_json(versions, expected, label);
    cJSON_Delete(versions);
    cJSON_Delete(hint);
}

/** fixture-one-host boots at host_version, with runtime at runtime_version and the other library as list_foundation has it. */
static void expect_fixture_host(const install_base *base, const char *runtime_version, const char *host_version,
                                const char *label) {
    char expected[256];
    snprintf(expected, sizeof expected,
             "{\"libraries\":{\"runtime\":\"%s\",\"forebay-library\":\"0.1.2\"},\"host\":\"%s\"}", runtime_version,
             host_version);
    expect_hint(base, "fixture-one-host", expected, label);
}

#define OLD_HOST_HINT "{\"libraries\":{\"runtime\":\"0.1.0\"},\"host\":\"1.0.0\"}"
#define NEW_HOST_HINT "{\"libraries\":{\"runtime\":\"0.2.0\"},\"host\":\"1.1.0\"}"

static void refuses_other_files_under_an_installed_version_having_changed_nothing(void) {
    install_base base;
    char library[256];
    start_install_base(&base, "ecosystem", "other-files");
    install_and_list_newer(&base);
    list_file(&base, catalog_item(&base, "viewer", "plugin", "fixture-one", "1.0.0"), "viewer", "1.0.0", "plugin.json",
              "{\"id\": \"viewer\", \"rebuilt\": true}", 0);
    write_catalog(&base);
    expect_refused(install_with(&base, "{}", NULL), "viewer@1.0.0", "other files under viewer 1.0.0");
    snprintf(library, sizeof library, "libraries/runtime/0.2.0/%s/library.bin", runtime_platform_key());
    CHECK(!exists_in(base.cache, library) && !exists_in(base.cache, "bundles/spisor-host/1.1.0/host.json"));
    expect_hint(&base, "spisor-host", OLD_HOST_HINT, "the old set still boots");
    char *manifest = text_in(base.cache, "bundles/viewer/1.0.0/plugin.json");
    CHECK(manifest != NULL && strstr(manifest, "rebuilt") == NULL);
    spisor_memory_release(manifest);
    finish_install_base(&base);
}

/** The run record of a window of loader some-loader that this process keeps open, or of what else its members say. */
static void open_a_window(const install_base *base, const char *members) {
    char record[512];
    snprintf(record, sizeof record,
             "{\"pid\": %d, \"aliveAt\": %.0f, \"checkMilliseconds\": 60000, %s\"run\": {\"some-loader\": \"1.0.0\"}}",
             (int)fixture_process_id(), runtime_now_milliseconds(), members);
    write_in(base->state, "bundles/runs/some-loader/window.json", record);
}

static void refuses_to_replace_what_an_open_window_or_an_action_runs(const char *members) {
    install_base base;
    start_install_base(&base, "ecosystem", "open-window");
    install_and_list_newer(&base);
    open_a_window(&base, members);
    expect_refused(install_with(&base, "{}", NULL), "an open window of some-loader still runs",
                   "an install beside an open window");
    CHECK(!exists_in(base.cache, "bundles/spisor-host/1.1.0/host.json"));
    expect_hint(&base, "spisor-host", OLD_HOST_HINT, "the window's set still boots");
    char *record = runtime_joined(base.state, "bundles/runs/some-loader/window.json");
    spisor_remove_file_in_place(record);
    spisor_memory_release(record);
    cJSON_Delete(expect_report(install_with(&base, "{}", NULL), "once it is closed"));
    expect_hint(&base, "spisor-host", NEW_HOST_HINT, "the new set boots");
    finish_install_base(&base);
}

#if defined(_WIN32)
#define EXECUTABLE_SUFFIX ".exe"
#else
#define EXECUTABLE_SUFFIX ""
#endif

/** Its id alone can be another program's by the time the user reads it, so the fix names this test's program with it. */
static void expect_fix_names_process(const char *fix, double pid) {
    char process[128];
    snprintf(process, sizeof process, "end process %.0f (install_ecosystem_test" EXECUTABLE_SUFFIX
             "), but only while it still has that name", pid);
    if (fix == NULL || strstr(fix, process) == NULL) {
        fprintf(stderr, "expected a fix with \"%s\", got \"%s\"\n", process, fix == NULL ? "" : fix);
        check_failures++;
    }
}

/** A window that hangs for good shows nothing to close, so the refusal names its process. */
static void refuses_beside_a_window_that_hangs_and_names_its_process(void) {
    install_base base;
    char record[512];
    double pid = (double)fixture_process_id();
    start_install_base(&base, "ecosystem", "hanging-window");
    install_and_list_newer(&base);
    snprintf(record, sizeof record,
             "{\"format\": 1, \"pid\": %.0f, \"started\": %.0f, \"aliveAt\": %.0f, \"checkMilliseconds\": 5000, "
             "\"run\": {\"some-loader\": \"1.0.0\"}}",
             pid, runtime_process_start(pid), runtime_now_milliseconds() - 60000);
    write_in(base.state, "bundles/runs/some-loader/window.json", record);
    catalog_answer answer = install_with(&base, "{}", NULL);
    expect_fix_names_process(text_at(answer.tree, "fix"), pid);
    expect_refused(answer, "an open window of some-loader still runs", "an install beside a window that hangs");
    CHECK(!exists_in(base.cache, "bundles/spisor-host/1.1.0/host.json"));
    CHECK(exists_in(base.state, "bundles/runs/some-loader/window.json"));
    finish_install_base(&base);
}

/** Lists a spisor-boot of content, and an executable beside it, in a listed version of spisor-host. */
static void add_boot_stub(install_base *base, const char *version, const char *content) {
    cJSON *versions = cJSON_GetObjectItemCaseSensitive(cJSON_GetObjectItemCaseSensitive(base->items, "spisor-host"), "versions");
    cJSON *files = cJSON_GetObjectItemCaseSensitive(cJSON_GetObjectItemCaseSensitive(versions, version), "files");
    char name[128];
    snprintf(name, sizeof name, "%s/spisor-host" EXECUTABLE_SUFFIX, runtime_platform_key());
    cJSON_AddItemToObject(files, name, served_reference(base, "spisor-host", version, name, "host"));
    snprintf(name, sizeof name, "%s/spisor-boot" EXECUTABLE_SUFFIX, runtime_platform_key());
    cJSON_AddItemToObject(files, name, served_reference(base, "spisor-host", version, name, content));
}

/** States form at a listed version of id, or removes what it states for 0. */
static void list_at_form(const install_base *base, const char *id, const char *version, int form) {
    const cJSON *item = cJSON_GetObjectItemCaseSensitive(base->items, id);
    cJSON *listed = cJSON_GetObjectItemCaseSensitive(cJSON_GetObjectItemCaseSensitive(item, "versions"), version);
    if (form == 0) {
        cJSON_DeleteItemFromObjectCaseSensitive(listed, RUNTIME_LIBRARY_FORM_MEMBER);
    } else {
        state_library_form(item, listed, form);
    }
}

#define FIXTURE_HOST_JSON "\"entry\": \"program\", \"runtime\": \"native\"}"

static void list_fixture_host(install_base *base, const char *version, int form) {
    list_language_host(base, "fixture-one", "native", version, "{" FIXTURE_HOST_JSON);
    list_at_form(base, "fixture-one-host", version, form);
}

static void expect_starter(const install_base *base, const char *expected, const char *label) {
    char *starter = text_in(base->cache, "boot/spisor-boot" EXECUTABLE_SUFFIX);
    check_text(starter, expected, label);
    spisor_memory_release(starter);
}

/** An install answers that said, and every host still boots what it did, by the starter that was there. */
static void expect_mixed_set_stays_out(install_base *base, const char *said, const char *label) {
    write_catalog(base);
    cJSON *report = expect_report(install_with(base, "{}", NULL), label);
    char *unavailable = cJSON_PrintUnformatted(cJSON_GetObjectItemCaseSensitive(report, "unavailable"));
    if (unavailable == NULL || strstr(unavailable, said) == NULL || strstr(unavailable, "runs on unchanged") == NULL) {
        fprintf(stderr, "%s: expected \"%s\", got %s\n", label, said, unavailable == NULL ? "nothing" : unavailable);
        check_failures++;
    }
    expect_hint(base, "spisor-host", OLD_HOST_HINT, label);
    expect_fixture_host(base, "0.1.0", "1.0.0", label);
    expect_starter(base, "stub", label);
    cJSON_free(unavailable);
    cJSON_Delete(report);
}

static void start_installed(install_base *base, const char *label) {
    start_install_base(base, "ecosystem", label);
    list_ecosystem(base);
    add_boot_stub(base, "1.0.0", "stub");
    write_catalog(base);
    cJSON_Delete(install_defaults(base, ""));
}

static void keeps_a_library_and_a_host_of_two_forms_out_of_use(void) {
    install_base base;
    start_installed(&base, "forms");
    list_host(&base, "spisor-host", "1.1.0", "native", NULL);
    add_boot_stub(&base, "1.1.0", "newer stub");
    list_library(&base, "runtime", "0.2.0");
    list_fixture_host(&base, "1.1.0", 0);
    expect_mixed_set_stays_out(&base, "fixture-one-host 1.1.0 cannot load", "a host stating no form");
    list_fixture_host(&base, "1.1.0", 1);
    list_at_form(&base, "runtime", "0.2.0", 2);
    expect_mixed_set_stays_out(&base, "cannot load runtime 0.2.0", "a library of a later form");
    list_at_form(&base, "runtime", "0.2.0", 1);
    write_catalog(&base);
    cJSON *report = expect_report(install_with(&base, "{}", NULL), "once they fit");
    expect_hint(&base, "spisor-host", NEW_HOST_HINT, "once they fit");
    expect_starter(&base, "newer stub", "once they fit");
    expect_member(report, "installed", "[]", "what was fetched before is fetched once");
    cJSON_Delete(report);
    finish_install_base(&base);
}

static void unlist_the_other_library(install_base *base) {
    cJSON *item = base->items->child;
    while (item != NULL) {
        cJSON *next = item->next;
        if (strcmp(text_at(item, "kind"), "library") == 0 && strcmp(item->string, "runtime") != 0) {
            cJSON_Delete(cJSON_DetachItemViaPointer(base->items, item));
        }
        item = next;
    }
}

/** `catalog build` leaves a library of another form out, so this is what a catalog built while one lags lists. */
static void keeps_a_newer_set_out_of_use_beside_a_library_listed_no_more(void) {
    install_base base;
    start_installed(&base, "forms-unlisted");
    unlist_the_other_library(&base);
    list_library(&base, "runtime", "0.2.0");
    list_at_form(&base, "runtime", "0.2.0", 2);
    list_fixture_host(&base, "2.0.0", 2);
    expect_mixed_set_stays_out(&base, "fixture-one-host 2.0.0 cannot load", "a library listed no more");
    finish_install_base(&base);
}

/** A sweep keeps the newest installed version as the way back, so one kept out of use goes once a newer one is there. */
static void sweeps_what_was_kept_out_of_use_once_a_newer_version_is_in_use(void) {
    install_base base;
    start_installed(&base, "forms-swept");
    list_fixture_host(&base, "1.1.0", 0);
    expect_mixed_set_stays_out(&base, "fixture-one-host 1.1.0 cannot load", "before the sweep");
    CHECK(exists_in(base.cache, "bundles/fixture-one-host/1.1.0"));
    list_fixture_host(&base, "1.2.0", 1);
    write_catalog(&base);
    cJSON_Delete(expect_report(install_with(&base, "{}", NULL), "a version that fits"));
    cJSON_Delete(runtime_cache_sweep_versions(base.cache, base.state, runtime_now_milliseconds()));
    CHECK(!exists_in(base.cache, "bundles/fixture-one-host/1.1.0") &&
          exists_in(base.cache, "bundles/fixture-one-host/1.2.0"));
    finish_install_base(&base);
}

/** What is kept as the way back is named by the record of the set, which an install kept out of use does not write. */
static void keeps_the_version_before_beside_one_kept_out_of_use(void) {
    install_base base;
    start_installed(&base, "forms-way-back");
    list_fixture_host(&base, "1.1.0", 1);
    write_catalog(&base);
    cJSON_Delete(expect_report(install_with(&base, "{}", NULL), "a version that fits"));
    list_fixture_host(&base, "1.2.0", 0);
    write_catalog(&base);
    cJSON_Delete(expect_report(install_with(&base, "{}", NULL), "one that does not"));
    cJSON_Delete(runtime_cache_sweep_versions(base.cache, base.state, runtime_now_milliseconds()));
    CHECK(exists_in(base.cache, "bundles/fixture-one-host/1.0.0") &&
          exists_in(base.cache, "bundles/fixture-one-host/1.1.0") &&
          exists_in(base.cache, "bundles/fixture-one-host/1.2.0"));
    finish_install_base(&base);
}

/** The catalog joins every source, so one that lists what nobody uses must not hold up the rest. */
static void installs_whatever_form_an_item_nobody_uses_states(void) {
    install_base base;
    start_installed(&base, "forms-unused");
    list_host(&base, "spisor-host", "1.1.0", "native", NULL);
    list_library(&base, "runtime", "0.2.0");
    list_library(&base, "stranger-library", "1.0.0");
    list_at_form(&base, "stranger-library", "1.0.0", 0);
    list_language_host(&base, "fixture-two", "native", "1.0.0", "{" FIXTURE_HOST_JSON);
    list_at_form(&base, "fixture-two-host", "1.0.0", 0);
    write_catalog(&base);
    cJSON_Delete(expect_report(install_with(&base, "{}", NULL), "beside items nobody uses"));
    expect_hint(&base, "spisor-host", NEW_HOST_HINT, "beside items nobody uses");
    finish_install_base(&base);
}

/** The catalog still lists a version of before, which only a pin asks for. */
static void names_the_pin_that_keeps_a_newer_set_out_of_use(void) {
    install_base base;
    start_installed(&base, "forms-pinned");
    list_library(&base, "runtime", "0.0.9");
    list_library(&base, "runtime", "0.1.0");
    list_at_form(&base, "runtime", "0.0.9", 0);
    set_portable(&base, "plugins.runtime.pin", cJSON_CreateString("0.0.9"));
    expect_mixed_set_stays_out(&base, "plugins.runtime.pin", "a pin to a library of before");
    finish_install_base(&base);
}

/** Installs fixture-one-host 0.9.0 with host_json, then pins it there while the catalog lists a newer one alone. */
static void pin_an_unlisted_host(install_base *base, const char *label, const char *host_json) {
    start_install_base(base, "ecosystem", label);
    list_ecosystem(base);
    cJSON_DeleteItemFromObjectCaseSensitive(base->items, "fixture-one-host");
    list_language_host(base, "fixture-one", "native", "0.9.0", host_json);
    write_catalog(base);
    cJSON_Delete(install_defaults(base, ""));
    cJSON_DeleteItemFromObjectCaseSensitive(base->items, "fixture-one-host");
    list_language_host(base, "fixture-one", "native", "1.0.0", "{" FIXTURE_HOST_JSON);
    list_library(base, "runtime", "0.2.0");
    write_catalog(base);
    set_portable(base, "plugins.fixture-one-host.pin", cJSON_CreateString("0.9.0"));
}

static void reads_the_form_of_an_installed_host_the_catalog_lists_no_more(void) {
    install_base base;
    pin_an_unlisted_host(&base, "unlisted-form", "{\"libraryForm\": 1, " FIXTURE_HOST_JSON);
    cJSON_Delete(expect_report(install_with(&base, "{}", NULL), "a pinned host of this form"));
    expect_fixture_host(&base, "0.2.0", "0.9.0", "a pinned host of this form");
    finish_install_base(&base);
    pin_an_unlisted_host(&base, "unlisted-before", "{" FIXTURE_HOST_JSON);
    cJSON_Delete(expect_report(install_with(&base, "{}", NULL), "a pinned host of before"));
    expect_fixture_host(&base, "0.1.0", "0.9.0", "a pinned host of before");
    finish_install_base(&base);
}

static void installs_beside_an_open_window_what_it_does_not_replace(void) {
    install_base base;
    start_install_base(&base, "ecosystem", "beside-window");
    list_ecosystem(&base);
    cJSON_Delete(install_defaults(&base, ""));
    open_a_window(&base, "");
    list_plugin(&base, "later", "1.0.0", "fixture-one");
    write_catalog(&base);
    cJSON *report = expect_report(install_with(&base, "{\"requested\": [\"later\"]}", NULL),
                                  "a plugin beside a window");
    expect_member(report, "enabled", "[\"later\"]", "enabled beside a window");
    cJSON_Delete(report);
    finish_install_base(&base);
}

static void has_every_host_boot_the_new_set_and_keeps_the_old_one(void) {
    install_base base;
    char library[256];
    start_install_base(&base, "ecosystem", "every-host");
    install_and_list_newer(&base);
    cJSON_DeleteItemFromObjectCaseSensitive(base.items, "fixture-one-host");
    cJSON_DeleteItemFromObjectCaseSensitive(base.items, "announcer");
    cJSON_DeleteItemFromObjectCaseSensitive(base.items, "viewer");
    write_catalog(&base);
    cJSON_Delete(expect_report(install_with(&base, "{}", NULL), "a catalog without the language's host"));
    expect_hint(&base, "spisor-host", NEW_HOST_HINT, "spisor-host");
    expect_fixture_host(&base, "0.2.0", "1.0.0", "a host the catalog does not list");
    snprintf(library, sizeof library, "libraries/runtime/0.1.0/%s/library.bin", runtime_platform_key());
    CHECK(exists_in(base.cache, library) && exists_in(base.cache, "bundles/spisor-host/1.0.0/host.json"));
    finish_install_base(&base);
}

static void keeps_the_installed_set_when_part_of_the_new_one_cannot_be_stored(void) {
    install_base base;
    start_install_base(&base, "ecosystem", "half-stored");
    install_and_list_newer(&base);
    list_language_host(&base, "fixture-one", "native", "1.1.0", "{\"entry\": \"program\", \"runtime\": \"native\"}");
    write_catalog(&base);
    char *served = runtime_joined(base.catalog, "files/fixture-one-host/1.1.0/host.json");
    spisor_remove_file_in_place(served);
    spisor_memory_release(served);
    cJSON *report = expect_report(install_with(&base, "{}", NULL), "a set that is not whole");
    char *unavailable = cJSON_PrintUnformatted(cJSON_GetObjectItemCaseSensitive(report, "unavailable"));
    CHECK(unavailable != NULL && strstr(unavailable, "the installed ones stay in use") != NULL);
    cJSON_free(unavailable);
    cJSON_Delete(report);
    expect_hint(&base, "spisor-host", OLD_HOST_HINT, "spisor-host stays");
    expect_fixture_host(&base, "0.1.0", "1.0.0", "the language's host stays");
    finish_install_base(&base);
}

static void registers_the_host_at_install_keeping_its_provenance_on_a_later_install(void) {
    install_base base;
    start_install_base(&base, "ecosystem", "registers");
    list_ecosystem(&base);
    double before = runtime_now_milliseconds();
    cJSON_Delete(install_defaults(&base, ""));
    cJSON *registration = json_in(base.state, "hosts/spisor-host.json");
    const cJSON *provenance = cJSON_GetObjectItemCaseSensitive(registration, "provenance");
    check_text(text_at(provenance, "method"), "catalog", "provenance method");
    check_text(text_at(provenance, "version"), "1.0.0", "provenance version");
    char *location = runtime_joined(base.cache, "bundles/spisor-host/1.0.0");
    check_text(text_at(provenance, "location"), location, "provenance location");
    double installed_at = 0;
    CHECK(runtime_catalog_parse_time(text_at(provenance, "installedAt"), &installed_at));
    CHECK(installed_at >= before - 1000 && installed_at <= runtime_now_milliseconds());
    cJSON_Delete(install_defaults(&base, ""));
    cJSON *again = json_in(base.state, "hosts/spisor-host.json");
    char *first = cJSON_PrintUnformatted(provenance);
    expect_json(cJSON_GetObjectItemCaseSensitive(again, "provenance"), first, "provenance kept");
    cJSON_free(first);
    cJSON_Delete(again);
    spisor_memory_release(location);
    cJSON_Delete(registration);
    finish_install_base(&base);
}

#define OLD_HOST_FILE "bundles/forebay-host/1.0.0/host.json"
#define OLD_STUB_FILE "boot/forebay-boot" EXECUTABLE_SUFFIX
#define OLD_FILE_CONTENT "left by an earlier install"

/** The ecosystem catalog, its host build carrying the host executable and the boot stub for this platform. */
static void list_ecosystem_carrying_the_boot_stub(install_base *base) {
    list_foundation(base);
    add_boot_stub(base, "1.0.0", "stub");
    list_plugin(base, "announcer", "1.0.0", "fixture-one");
    list_plugin(base, "viewer", "1.0.0", "fixture-one");
    write_catalog(base);
}

static void installs_beside_a_cache_laid_out_under_the_old_names(void) {
    install_base base;
    start_install_base(&base, "ecosystem", "old-names");
    list_ecosystem_carrying_the_boot_stub(&base);
    write_in(base.cache, OLD_HOST_FILE, OLD_FILE_CONTENT);
    write_in(base.cache, OLD_STUB_FILE, OLD_FILE_CONTENT);
    cJSON_Delete(install_defaults(&base, ""));
    char *stub = text_in(base.cache, "boot/spisor-boot" EXECUTABLE_SUFFIX);
    check_text(stub, "stub", "spisor-boot placed");
    cJSON *registration = json_in(base.state, "hosts/spisor-host.json");
    CHECK(registration != NULL);
    char *old_host = text_in(base.cache, OLD_HOST_FILE);
    char *old_stub = text_in(base.cache, OLD_STUB_FILE);
    check_text(old_host, OLD_FILE_CONTENT, "old host bundle untouched");
    check_text(old_stub, OLD_FILE_CONTENT, "old boot stub untouched");
    spisor_memory_release(old_stub);
    spisor_memory_release(old_host);
    cJSON_Delete(registration);
    spisor_memory_release(stub);
    finish_install_base(&base);
}

/** An https source nothing answers: its check fails at once, and it is recorded all the same. */
#define UNREACHABLE_SOURCE "https://127.0.0.1:1/catalog.json"

static void records_an_https_source_in_the_portable_layer_even_when_its_check_fails(void) {
    install_base base;
    start_install_base(&base, "ecosystem", "https-source");
    list_ecosystem(&base);
    cJSON_Delete(install_defaults(&base, ""));
    cJSON *sources = local_sources(&base);
    cJSON *https = cJSON_CreateObject();
    cJSON_AddStringToObject(https, "kind", "https");
    cJSON_AddStringToObject(https, "url", UNREACHABLE_SOURCE);
    cJSON_AddItemToArray(sources, https);
    cJSON *argument = cJSON_CreateObject();
    cJSON_AddItemToObject(argument, "sources", sources);
    char *extra = cJSON_PrintUnformatted(argument);
    cJSON_Delete(argument);
    cJSON *report = expect_report(install_with(&base, extra, NULL), "https source");
    cJSON_free(extra);
    const cJSON *failed = cJSON_GetArrayItem(cJSON_GetObjectItemCaseSensitive(report, "unavailable"), 0);
    check_text(text_at(failed, "id"), "catalog", "failed check reported");
    cJSON *portable = ecosystem_settings(&base, 0, 1);
    expect_member(portable, "catalog", "{\"sources\":[{\"kind\":\"https\",\"url\":\"" UNREACHABLE_SOURCE "\"}]}",
                  "https in the portable layer");
    cJSON *merged = ecosystem_settings(&base, 1, 1);
    const cJSON *listed = value_at(merged, "catalog/sources");
    CHECK(cJSON_GetArraySize(listed) == 2);
    check_text(text_at(cJSON_GetArrayItem(listed, 1), "url"), UNREACHABLE_SOURCE, "https after the local source");
    cJSON_Delete(merged);
    cJSON_Delete(portable);
    cJSON_Delete(report);
    finish_install_base(&base);
}

static void expect_refused_naming(catalog_answer answer, const char *reason, const char *cause) {
    const char *message = text_at(answer.tree, "message");
    CHECK(answer.status == SPISOR_REFUSED);
    if (message == NULL || strstr(message, reason) == NULL || strstr(message, cause) == NULL) {
        fprintf(stderr, "expected a refusal with %s and %s, got %s\n", reason, cause, message == NULL ? "none" : message);
        check_failures++;
    }
    cJSON_Delete(answer.tree);
}

/** Replaces what the cache keeps of the local index by one that is no catalog. */
static void spoil_kept_index(const install_base *base, const char *index) {
    runtime_catalog_location source = {1, index};
    runtime_catalog_state spoilt = {NULL, NULL, "{"};
    char *location = runtime_catalog_location_of(&source);
    char *path = runtime_catalog_state_path(base->cache, location);
    CHECK(runtime_catalog_write_state(path, &spoilt) == SPISOR_OK);
    spisor_memory_release(path);
    spisor_memory_release(location);
}

/** A folder can go between two calls of one install, as while the user answers a question. */
static void goes_by_a_kept_index_only_for_a_recorded_source(void) {
    install_base base;
    start_install_base(&base, "ecosystem", "kept-index");
    list_ecosystem(&base);
    cJSON_Delete(install_defaults(&base, ""));
    char *index = index_path_of(&base);
    CHECK(spisor_remove_file_in_place(index));
    expect_refused_naming(install_with(&base, "{}", NULL), "no catalog source yields a catalog",
                          " could not be checked: the file could not be read");
    cJSON *report = expect_report(install_with(&base, "{\"recorded\": true}", NULL), "a recorded source that is gone");
    check_text(text_at(cJSON_GetArrayItem(value_at(report, "unavailable"), 0), "id"), "gone-catalog", "a note");
    cJSON_Delete(report);
    spoil_kept_index(&base, index);
    expect_refused_naming(install_with(&base, "{\"recorded\": true}", NULL), "no catalog source yields a catalog",
                          " is gone");
    spisor_memory_release(index);
    finish_install_base(&base);
}

static void refuses_having_written_nothing_when_no_source_yields_a_catalog(void) {
    install_base base;
    start_install_base(&base, "ecosystem", "no-catalog");
    char *before = tree_snapshot(base.root, "/cache");
    catalog_answer answer = install_with(&base, "{\"defaults\": " PLUGINS "}", NULL);
    char *after = tree_snapshot(base.root, "/cache");
    CHECK(answer.status == SPISOR_REFUSED);
    CHECK(strstr(text_at(answer.tree, "message") == NULL ? "" : text_at(answer.tree, "message"),
                 "no catalog source yields a catalog") != NULL);
    CHECK(strstr(text_at(answer.tree, "message") == NULL ? "" : text_at(answer.tree, "message"),
                 " could not be checked: the file could not be read") != NULL);
    check_text(after, before, "everything but the catalog cache after a refused install");
    CHECK(!exists_in(base.root, "state"));
    spisor_memory_release(after);
    spisor_memory_release(before);
    cJSON_Delete(answer.tree);
    finish_install_base(&base);
}

static void answers_malformed_for_a_source_that_is_neither_local_nor_https(void) {
    install_base base;
    start_install_base(&base, "ecosystem", "bad-source");
    list_ecosystem(&base);
    catalog_answer answer = install_with(&base, "{\"sources\": [{\"kind\": \"ftp\", \"url\": \"ftp://x\"}]}", NULL);
    expect_cache_refusal_malformed(answer, "sources", "bad source kind");
    cJSON_Delete(answer.tree);
    answer = install_with(&base, "{\"sources\": [{\"kind\": \"local\"}]}", NULL);
    expect_cache_refusal_malformed(answer, "sources", "local source without a path");
    cJSON_Delete(answer.tree);
    CHECK(!exists_in(base.cache, "bundles"));
    finish_install_base(&base);
}

static void acquires_no_javascript_runtime_for_a_catalog_with_no_javascript_item(void) {
    install_base base;
    start_install_base(&base, "ecosystem", "no-javascript");
    list_ecosystem(&base);
    char *manifest = typescript_host_json("1.2.3", "22.18.0", "file:///nowhere/node.zip",
                                          "0000000000000000000000000000000000000000000000000000000000000000");
    list_language_host(&base, "typescript", "javascript", "1.0.0", manifest);
    spisor_memory_release(manifest);
    write_catalog(&base);
    cJSON *report = install_defaults(&base, "");
    CHECK(cJSON_GetObjectItemCaseSensitive(report, "javascript") == NULL);
    expect_member(report, "unavailable", "[]", "nothing unavailable");
    CHECK(!exists_in(base.cache, "runtimes") && !exists_in(base.cache, "bundles/typescript-host"));
    cJSON_Delete(report);
    finish_install_base(&base);
}

/** A served runtime build install.runtime is pointed at: its archive's file: url and SHA-256. */
typedef struct served_build {
    char url[2048];
    char sha256[DOWNLOAD_SHA256_HEX_SIZE];
} served_build;

/** Bytes that do not compress, so an archive of them takes long enough to fetch and unpack that two installs overlap. */
static void write_incompressible(const char *path, size_t size) {
    char *bytes = spisor_memory_allocate(size);
    unsigned long state = 2463534242UL;
    for (size_t index = 0; index < size; index++) {
        state ^= state << 13;
        state ^= state >> 17;
        state ^= state << 5;
        bytes[index] = (char)(state & 0xff);
    }
    char *parent = runtime_joined(path, "..");
    CHECK(spisor_make_directories(parent) == SPISOR_OK);
    CHECK(spisor_replace_file(path, (const uint8_t *)bytes, size) == SPISOR_OK);
    spisor_memory_release(parent);
    spisor_memory_release(bytes);
}

/** Packs a one-file runtime archive of size bytes with the OS's tar, for typescript-host's host.json to pin. */
static void serve_runtime_build(install_base *base, size_t size, served_build *served) {
    char stem[64];
    char member[96];
    char archive_name[96];
    node_archive_stem("1.2.3", stem, sizeof stem);
#if defined(_WIN32)
    snprintf(member, sizeof member, "%s/node.exe", stem);
    snprintf(archive_name, sizeof archive_name, "%s.zip", stem);
#else
    snprintf(member, sizeof member, "%s/bin/node", stem);
    snprintf(archive_name, sizeof archive_name, "%s.tar.gz", stem);
#endif
    char *packing = runtime_joined(base->root, "packing");
    char *executable = runtime_joined(packing, member);
    write_incompressible(executable, size);
    char *archive = runtime_joined(base->root, archive_name);
    cJSON *arguments = cJSON_CreateArray();
#if defined(_WIN32)
    wchar_t folder[MAX_PATH];
    UINT length = GetSystemDirectoryW(folder, MAX_PATH);
    char narrow[4 * MAX_PATH];
    int written = WideCharToMultiByte(CP_UTF8, 0, folder, (int)length, narrow, (int)sizeof narrow - 1, NULL, NULL);
    narrow[written] = 0;
    char *tar = runtime_joined(narrow, "tar.exe");
    cJSON_AddItemToArray(arguments, cJSON_CreateString("-a"));
    cJSON_AddItemToArray(arguments, cJSON_CreateString("-cf"));
#else
    char *tar = runtime_joined(spisor_probe_file("/usr/bin/tar") == SPISOR_FILE_PRESENT ? "/usr/bin" : "/bin", "tar");
    cJSON_AddItemToArray(arguments, cJSON_CreateString("-czf"));
#endif
    cJSON_AddItemToArray(arguments, cJSON_CreateString(archive));
    cJSON_AddItemToArray(arguments, cJSON_CreateString("-C"));
    cJSON_AddItemToArray(arguments, cJSON_CreateString(packing));
    cJSON_AddItemToArray(arguments, cJSON_CreateString(stem));
    int exit_code = -1;
    char *problem = NULL;
    CHECK(runtime_run_to_exit(tar, arguments, 120000, NULL, &exit_code, NULL, &problem) && exit_code == 0);
    CHECK(spisor_sha256_file(archive, served->sha256) == SPISOR_OK);
    char *url = NULL;
    runtime_catalog_file_url_of_path(RUNTIME_HOST_IS_WINDOWS, archive, &url);
    snprintf(served->url, sizeof served->url, "%s", url);
    spisor_memory_release(url);
    spisor_memory_release(problem);
    spisor_memory_release(tar);
    cJSON_Delete(arguments);
    spisor_memory_release(archive);
    spisor_memory_release(executable);
    spisor_memory_release(packing);
}

static void acquires_the_javascript_runtime_and_its_host_for_a_javascript_plugin(void) {
    install_base base;
    start_install_base(&base, "ecosystem", "javascript");
    list_foundation(&base);
    list_plugin(&base, "scripted", "1.0.0", "typescript");
    list_library(&base, "forebay-library", "0.1.2");
    served_build served;
    serve_runtime_build(&base, 64, &served);
    char *manifest = typescript_host_json("1.2.3", "22.18.0", served.url, served.sha256);
    list_language_host(&base, "typescript", "javascript", "1.0.0", manifest);
    spisor_memory_release(manifest);
    write_catalog(&base);
    cJSON *report = expect_report(install_with(&base, "{\"defaults\": [\"scripted\"]}", NULL), "javascript");
    expect_installed_ids(report, "[\"forebay-library\",\"runtime\",\"scripted\",\"spisor-host\",\"typescript-host\"]", "with its host");
    const cJSON *javascript = cJSON_GetObjectItemCaseSensitive(report, "javascript");
    CHECK(javascript != NULL && cJSON_IsTrue(cJSON_GetObjectItemCaseSensitive(javascript, "fetched")) &&
          spisor_probe_file(text_at(javascript, "executable")) == SPISOR_FILE_PRESENT);
    check_text(text_at(javascript, "version"), "1.2.3", "the version typescript-host's host.json pins");
    cJSON *hint = recorded_hint(base.cache, "typescript-host");
    cJSON *versions = hinted_versions(hint);
    expect_json(versions, "{\"libraries\":{\"runtime\":\"0.1.0\",\"forebay-library\":\"0.1.2\"},\"host\":\"1.0.0\"}", "typescript-host hint");
    cJSON_Delete(versions);
    cJSON_Delete(hint);
    cJSON_Delete(report);
    finish_install_base(&base);
}

/** A plugin whose language has no host item in any catalog source cannot run, so install reports it and leaves it. */
static void reports_a_plugin_whose_language_no_catalog_source_hosts_and_installs_the_rest(void) {
    install_base base;
    start_install_base(&base, "ecosystem", "unhosted");
    list_ecosystem(&base);
    list_plugin(&base, "spoken", "1.0.0", "lua");
    write_catalog(&base);
    cJSON *report = expect_report(install_with(&base, "{\"defaults\": [\"announcer\", \"spoken\"]}", NULL), "unhosted");
    expect_installed_ids(report, "[\"announcer\",\"fixture-one-host\",\"forebay-library\",\"runtime\",\"spisor-host\"]",
                         "the hosted plugin installed");
    const cJSON *unavailable = cJSON_GetObjectItemCaseSensitive(report, "unavailable");
    const cJSON *row = cJSON_GetArrayItem(unavailable, 0);
    CHECK(cJSON_GetArraySize(unavailable) == 1);
    check_text(text_at(row, "id"), "spoken", "the unhosted plugin reported");
    check_text(text_at(row, "message"),
               "plugins written in lua have no host: no catalog source lists lua-host, the language-host item that "
               "runs them",
               "the language named");
    check_text(text_at(row, "fix"), "add a catalog source listing lua-host, or disable the plugins written in lua",
               "the fix naming the language");
    CHECK(!exists_in(base.cache, "bundles/spoken") && !exists_in(base.cache, "bundles/lua-host"));
    cJSON_Delete(report);
    finish_install_base(&base);
}

/** Lists the interface item id, native, its bundle's host.json naming its entry. */
static void list_interface(install_base *base, const char *id) {
    list_file(base, catalog_item(base, id, "interface", "native", "0.1.0"), id, "0.1.0", "host.json",
              "{\"entry\": \"interface\", \"runtime\": \"native\"}", 0);
}

static void installs_and_hints_the_catalogs_one_interface(void) {
    install_base base;
    start_install_base(&base, "ecosystem", "interface");
    list_ecosystem(&base);
    list_interface(&base, "spisor-interface");
    write_catalog(&base);
    cJSON *report = install_defaults(&base, "");
    expect_installed_ids(report,
                         "[\"announcer\",\"fixture-one-host\",\"forebay-library\",\"runtime\",\"spisor-host\","
                         "\"spisor-interface\",\"viewer\"]",
                         "the interface installed with the ecosystem");
    cJSON *hint = recorded_hint(base.cache, "spisor-interface");
    check_text(text_at(hint, "host"), "0.1.0", "the interface hinted at its version");
    CHECK(value_at(hint, "libraries/runtime") != NULL);
    cJSON_Delete(hint);
    cJSON_Delete(report);
    finish_install_base(&base);
}

static void installs_no_interface_when_the_setting_says_none(void) {
    install_base base;
    start_install_base(&base, "ecosystem", "headless");
    list_ecosystem(&base);
    list_interface(&base, "spisor-interface");
    write_catalog(&base);
    set_portable(&base, "interface", cJSON_CreateString("none"));
    cJSON *report = install_defaults(&base, "");
    CHECK(!exists_in(base.cache, "bundles/spisor-interface") && !has_hint(base.cache, "spisor-interface"));
    expect_member(report, "unavailable", "[]", "a headless install reports nothing");
    cJSON_Delete(report);
    finish_install_base(&base);
}

static void reports_two_interfaces_none_chooses_naming_both_and_installs_neither(void) {
    install_base base;
    start_install_base(&base, "ecosystem", "two-interfaces");
    list_ecosystem(&base);
    list_interface(&base, "spisor-interface");
    list_interface(&base, "other-interface");
    write_catalog(&base);
    cJSON *report = install_defaults(&base, "");
    const cJSON *row = cJSON_GetArrayItem(cJSON_GetObjectItemCaseSensitive(report, "unavailable"), 0);
    check_text(text_at(row, "id"), "interface", "the interface setting reported");
    const char *message = text_at(row, "message");
    CHECK(message != NULL && strstr(message, "spisor-interface") != NULL && strstr(message, "other-interface") != NULL);
    const char *fix = text_at(row, "fix");
    CHECK(fix != NULL && strstr(fix, "interface setting") != NULL && strstr(fix, "none") != NULL);
    CHECK(!exists_in(base.cache, "bundles/spisor-interface") && !exists_in(base.cache, "bundles/other-interface"));
    cJSON_Delete(report);
    finish_install_base(&base);
}

static void installs_the_interface_the_setting_chooses(void) {
    install_base base;
    start_install_base(&base, "ecosystem", "chosen-interface");
    list_ecosystem(&base);
    list_interface(&base, "spisor-interface");
    list_interface(&base, "other-interface");
    write_catalog(&base);
    set_portable(&base, "interface", cJSON_CreateString("other-interface"));
    cJSON *report = install_defaults(&base, "");
    CHECK(exists_in(base.cache, "bundles/other-interface/0.1.0/host.json"));
    CHECK(!exists_in(base.cache, "bundles/spisor-interface"));
    expect_member(report, "unavailable", "[]", "nothing unavailable");
    cJSON_Delete(report);
    finish_install_base(&base);
}

static void installs_the_interface_and_no_host_item_when_no_plugin_is_enabled(void) {
    install_base base;
    start_install_base(&base, "ecosystem", "no-plugin");
    list_foundation(&base);
    list_interface(&base, "spisor-interface");
    write_catalog(&base);
    cJSON *report = expect_report(install_with(&base, "{\"defaults\": []}", NULL), "no plugin");
    expect_installed_ids(report, "[\"runtime\",\"spisor-host\",\"spisor-interface\"]", "the interface alone");
    cJSON *hint = recorded_hint(base.cache, "spisor-interface");
    check_text(text_at(hint, "host"), "0.1.0", "the interface hinted");
    CHECK(!exists_in(base.cache, "bundles/fixture-one-host") && !has_hint(base.cache, "fixture-one-host"));
    cJSON_Delete(hint);
    cJSON_Delete(report);
    finish_install_base(&base);
}

static void installs_the_host_of_an_enabled_plugin_s_language_and_no_other(void) {
    install_base base;
    start_install_base(&base, "ecosystem", "rust");
    list_foundation(&base);
    list_language_host(&base, "rust", "native", "1.0.0", "{\"entry\": \"weivel-host\", \"runtime\": \"native\"}");
    list_language_host(&base, "typescript", "javascript", "1.0.0",
                       "{\"entry\": \"weivel-host.mjs\", \"runtime\": \"javascript\"}");
    list_plugin(&base, "carved", "1.0.0", "rust");
    write_catalog(&base);
    cJSON *report = expect_report(install_with(&base, "{\"defaults\": [\"carved\"]}", NULL), "rust");
    expect_installed_ids(report, "[\"carved\",\"forebay-library\",\"runtime\",\"rust-host\",\"spisor-host\"]",
                         "the rust plugin and its host");
    cJSON *hint = recorded_hint(base.cache, "rust-host");
    check_text(text_at(hint, "host"), "1.0.0", "rust-host hinted");
    CHECK(!exists_in(base.cache, "bundles/typescript-host") && !has_hint(base.cache, "typescript-host"));
    CHECK(!exists_in(base.cache, "bundles/fixture-one-host"));
    cJSON_Delete(hint);
    cJSON_Delete(report);
    finish_install_base(&base);
}

static void answers_malformed_for_an_argument_with_no_usable_places(void) {
    catalog_answer answer = install_call(INSTALL_ECOSYSTEM, parsed("{\"sources\": [], \"places\": {}, \"environment\": {}}"));
    expect_malformed_released(answer, "portable", "no places");
}

/** The base another process of this suite created, its catalog already written, entered by its root folder. */
static void enter_install_base(install_base *base, const char *root) {
    snprintf(base->root, sizeof base->root, "%s", root);
    base->portable = runtime_joined(base->root, "portable");
    base->state = runtime_joined(base->root, "state");
    base->cache = runtime_joined(base->root, "cache");
    base->user = runtime_joined(base->root, "user");
    base->path = runtime_joined(base->root, "path");
    base->entries = runtime_joined(base->root, "path-entries");
    base->catalog = runtime_joined(base->root, "catalog");
    base->items = NULL;
}

/** Frees what enter_install_base made, leaving the folders to the process that created them. */
static void leave_install_base(install_base *base) {
    spisor_memory_release(base->portable);
    spisor_memory_release(base->state);
    spisor_memory_release(base->cache);
    spisor_memory_release(base->user);
    spisor_memory_release(base->path);
    spisor_memory_release(base->entries);
    spisor_memory_release(base->catalog);
}

/** The child half of the concurrent test: one install requesting the comma-separated plugins. */
static int run_child_install(const char *root, const char *requested) {
    install_base base;
    enter_install_base(&base, root);
    cJSON *argument = parsed("{\"choices\": {}}");
    cJSON *ids = cJSON_AddArrayToObject(argument, "requested");
    char copy[256];
    snprintf(copy, sizeof copy, "%s", requested);
    for (char *id = strtok(copy, ","); id != NULL; id = strtok(NULL, ",")) {
        cJSON_AddItemToArray(ids, cJSON_CreateString(id));
    }
    char *extra = cJSON_PrintUnformatted(argument);
    cJSON_Delete(argument);
    catalog_answer answer = install_with(&base, extra, NULL);
    cJSON_free(extra);
    int succeeded = answer.status == SPISOR_OK &&
                    cJSON_GetArraySize(cJSON_GetObjectItemCaseSensitive(answer.tree, "unavailable")) == 0;
    if (!succeeded) {
        char *printed = answer.tree == NULL ? NULL : cJSON_PrintUnformatted(answer.tree);
        fprintf(stderr, "child install: %s\n", printed == NULL ? "(nothing)" : printed);
        cJSON_free(printed);
    }
    cJSON_Delete(answer.tree);
    leave_install_base(&base);
    return succeeded ? 0 : 1;
}

static int child_exit_code(child_process *child) {
#if defined(_WIN32)
    DWORD code = 1;
    WaitForSingleObject(child->handle, 120000);
    GetExitCodeProcess(child->handle, &code);
    release_child(child);
    return (int)code;
#else
    int status = 0;
    waitpid((pid_t)child->pid, &status, 0);
    return WIFEXITED(status) ? WEXITSTATUS(status) : 1;
#endif
}

static void expect_intact(const install_base *base, const char *rest) {
    cJSON *argument = cJSON_CreateObject();
    char *directory = runtime_joined(base->cache, rest);
    cJSON_AddStringToObject(argument, "directory", directory);
    spisor_memory_release(directory);
    catalog_answer answer = cache_call(CACHE_CHECK, argument);
    check_text(text_at(answer.tree, "kind"), "intact", rest);
    cJSON_Delete(answer.tree);
}

/** Five plugins for each of two installs, so their settings writes interleave many times. */
static void list_many_plugins(install_base *base) {
    for (int index = 1; index <= 5; index++) {
        char first[32];
        char second[32];
        snprintf(first, sizeof first, "first-%d", index);
        snprintf(second, sizeof second, "second-%d", index);
        list_plugin(base, first, "1.0.0", "fixture-one");
        list_plugin(base, second, "1.0.0", "fixture-one");
    }
}

/** Whether the JavaScript runtime the installs acquired is unpacked intact: its marker names the executable's bytes. */
static int runtime_is_intact(const install_base *base) {
    char rest[256];
    snprintf(rest, sizeof rest, "runtimes/node/1.2.3/%s", runtime_platform_key());
    char *directory = runtime_joined(base->cache, rest);
    char stem[64];
    char member[96];
    node_archive_stem("1.2.3", stem, sizeof stem);
#if defined(_WIN32)
    snprintf(member, sizeof member, "%s/node.exe", stem);
#else
    snprintf(member, sizeof member, "%s/bin/node", stem);
#endif
    char *executable = runtime_joined(directory, member);
    char *marker = text_in(directory, ".unpacked");
    char hash[DOWNLOAD_SHA256_HEX_SIZE];
    int intact = marker != NULL && strlen(marker) == 130 && spisor_sha256_file(executable, hash) == SPISOR_OK &&
                 strncmp(marker + 65, hash, 64) == 0;
    spisor_memory_release(marker);
    spisor_memory_release(executable);
    spisor_memory_release(directory);
    return intact;
}

/** No acquisition left a staging folder behind in the runtime's version folder. */
static void expect_no_staging_left(const install_base *base) {
    char *versions = runtime_joined(base->cache, "runtimes/node/1.2.3");
    char prefix[64];
    snprintf(prefix, sizeof prefix, ".%s-staging-", runtime_platform_key());
    spisor_directory_listing listing;
    CHECK(spisor_list_directory(versions, &listing) == SPISOR_OK);
    for (size_t index = 0; index < listing.count; index++) {
        if (strncmp(listing.entries[index].name, prefix, strlen(prefix)) == 0) {
            fprintf(stderr, "a staging folder was left: %s\n", listing.entries[index].name);
            check_failures++;
        }
    }
    spisor_free_directory_listing(&listing);
    spisor_memory_release(versions);
}

/** What runtimes/javascript.json records: the acquired pin at its final executable. */
static void expect_recorded_runtime(const install_base *base) {
    cJSON *record = json_in(base->cache, "runtimes/javascript.json");
    char rest[256];
    char stem[64];
    node_archive_stem("1.2.3", stem, sizeof stem);
#if defined(_WIN32)
    snprintf(rest, sizeof rest, "runtimes/node/1.2.3/%s/%s/node.exe", runtime_platform_key(), stem);
#else
    snprintf(rest, sizeof rest, "runtimes/node/1.2.3/%s/%s/bin/node", runtime_platform_key(), stem);
#endif
    char *executable = runtime_joined(base->cache, rest);
    check_text(text_at(record, "name"), "node", "recorded name");
    check_text(text_at(record, "version"), "1.2.3", "recorded version");
    check_text(text_at(record, "source"), "acquired", "recorded source");
    check_text(text_at(record, "executable"), executable, "recorded executable");
    CHECK(cJSON_IsBool(cJSON_GetObjectItemCaseSensitive(record, "fetched")));
    spisor_memory_release(executable);
    cJSON_Delete(record);
}

/**
 * Two installs at once over one base, asking for different plugins and both acquiring the JavaScript
 * runtime, end with one consistent registry and cache, neither failing and neither losing the other's
 * settings.
 */
static void two_concurrent_installs_end_with_one_consistent_registry_and_cache(const char *self) {
    install_base base;
    start_install_base(&base, "ecosystem", "concurrent");
    list_ecosystem(&base);
    list_plugin(&base, "scripted", "1.0.0", "typescript");
    list_many_plugins(&base);
    list_library(&base, "forebay-library", "0.1.2");
    served_build served;
    serve_runtime_build(&base, 24 * 1024 * 1024, &served);
    char *manifest = typescript_host_json("1.2.3", "22.18.0", served.url, served.sha256);
    list_language_host(&base, "typescript", "javascript", "1.0.0", manifest);
    spisor_memory_release(manifest);
    cJSON *application = application_json("quill", "quill", "{}");
    list_loader(&base, "quill-loader", "1.0.0", application, "[]", 0, "[]");
    write_catalog(&base);
    write_in(base.path, "quill.cmd", "@echo off\r\n");
#if !defined(_WIN32)
    char *binary = runtime_joined(base.path, "quill");
    write_file(binary, "#!/bin/sh\n");
    CHECK(chmod(binary, 0755) == 0);
    spisor_memory_release(binary);
#endif
    const char *first_arguments[3] = {"--child", base.root, "announcer,first-1,first-2,first-3,first-4,first-5,scripted"};
    const char *second_arguments[3] = {"--child", base.root, "viewer,second-1,second-2,second-3,second-4,second-5,scripted"};
    child_process first = start_child(self, first_arguments, 3, 0, NULL);
    child_process second = start_child(self, second_arguments, 3, 0, NULL);
    CHECK(first.pid != 0 && second.pid != 0);
    CHECK(child_exit_code(&first) == 0);
    CHECK(child_exit_code(&second) == 0);
    cJSON *listed = cJSON_CreateObject();
    cJSON_AddItemToObject(listed, "places", places_of(&base));
    catalog_answer hosts = hosts_call(HOSTS_LIST, listed);
    CHECK(cJSON_GetArraySize(cJSON_GetObjectItemCaseSensitive(hosts.tree, "hosts")) == 2);
    expect_json(cJSON_GetObjectItemCaseSensitive(hosts.tree, "unreadable"), "[]", "no unreadable registration");
    cJSON_Delete(hosts.tree);
    const char *versions[7] = {"bundles/spisor-host/1.0.0", "bundles/announcer/1.0.0", "bundles/viewer/1.0.0",
                               "bundles/scripted/1.0.0", "bundles/typescript-host/1.0.0", "bundles/quill-loader/1.0.0",
                               NULL};
    for (size_t index = 0; versions[index] != NULL; index++) {
        expect_intact(&base, versions[index]);
    }
    CHECK(runtime_is_intact(&base));
    expect_no_staging_left(&base);
    expect_recorded_runtime(&base);
    cJSON *settings = ecosystem_settings(&base, 1, 1);
    const char *enabled[13] = {"announcer", "viewer", "scripted", "first-1", "first-2", "first-3", "first-4",
                               "first-5", "second-1", "second-2", "second-3", "second-4", "second-5"};
    for (size_t index = 0; index < 13; index++) {
        char slashed[64];
        snprintf(slashed, sizeof slashed, "plugins/%s/enabled", enabled[index]);
        if (!cJSON_IsTrue(value_at(settings, slashed))) {
            fprintf(stderr, "both installs' plugins enabled: %s is not\n", enabled[index]);
            check_failures++;
        }
    }
    CHECK(cJSON_GetArraySize(value_at(settings, "catalog/sources")) == 1);
    cJSON *references = json_in(base.state, "bundles/spisor-host.json");
    const cJSON *run = cJSON_GetObjectItemCaseSensitive(references, "run");
    CHECK(cJSON_HasObjectItem(run, "spisor-host") && cJSON_HasObjectItem(run, "scripted") &&
          (cJSON_HasObjectItem(run, "announcer") || cJSON_HasObjectItem(run, "viewer")));
    cJSON_Delete(settings);
    cJSON_Delete(references);
    finish_install_base(&base);
}

static const char *self_path(const char *argument) {
#if defined(_WIN32)
    static char path[MAX_PATH];
    DWORD length = GetModuleFileNameA(NULL, path, MAX_PATH);
    return length == 0 || length >= MAX_PATH ? argument : path;
#else
    return argument;
#endif
}

int main(int argc, char **argv) {
    download_allow_plain_http(1);
    if (argc == 4 && strcmp(argv[1], "--child") == 0) {
        return run_child_install(argv[2], argv[3]);
    }
    user_path_guard guard;
    guard_user_path(&guard);
    installs_the_host_the_runtime_and_the_defaults_and_records_them();
    records_the_binary_of_a_declared_c_library_in_the_boot_hint();
    reports_everything_cached_on_a_second_run();
    leaves_a_plugin_the_user_disabled_disabled();
    reports_an_item_with_no_build_for_this_platform_and_installs_the_rest();
    honours_a_pin_on_the_runtime_and_records_it_for_the_next_start();
    installs_and_enables_a_plugin_asked_for_by_name();
    enables_a_plugin_asked_for_by_name_even_when_the_user_turned_it_off();
    keeps_the_versions_the_host_scheduled_for_its_next_start();
    keeps_a_disabled_plugin_in_the_set();
    records_a_local_source_in_the_application_layer_never_the_portable_one();
    puts_the_source_installed_from_first_and_keeps_the_others();
    refuses_other_files_under_an_installed_version_having_changed_nothing();
    refuses_to_replace_what_an_open_window_or_an_action_runs("");
    refuses_to_replace_what_an_open_window_or_an_action_runs("\"action\": \"viewer\", ");
    refuses_beside_a_window_that_hangs_and_names_its_process();
    keeps_a_library_and_a_host_of_two_forms_out_of_use();
    keeps_a_newer_set_out_of_use_beside_a_library_listed_no_more();
    sweeps_what_was_kept_out_of_use_once_a_newer_version_is_in_use();
    keeps_the_version_before_beside_one_kept_out_of_use();
    installs_whatever_form_an_item_nobody_uses_states();
    names_the_pin_that_keeps_a_newer_set_out_of_use();
    reads_the_form_of_an_installed_host_the_catalog_lists_no_more();
    installs_beside_an_open_window_what_it_does_not_replace();
    has_every_host_boot_the_new_set_and_keeps_the_old_one();
    keeps_the_installed_set_when_part_of_the_new_one_cannot_be_stored();
    registers_the_host_at_install_keeping_its_provenance_on_a_later_install();
    installs_beside_a_cache_laid_out_under_the_old_names();
    records_an_https_source_in_the_portable_layer_even_when_its_check_fails();
    refuses_having_written_nothing_when_no_source_yields_a_catalog();
    goes_by_a_kept_index_only_for_a_recorded_source();
    answers_malformed_for_a_source_that_is_neither_local_nor_https();
    acquires_no_javascript_runtime_for_a_catalog_with_no_javascript_item();
    reports_a_plugin_whose_language_no_catalog_source_hosts_and_installs_the_rest();
    installs_and_hints_the_catalogs_one_interface();
    installs_no_interface_when_the_setting_says_none();
    reports_two_interfaces_none_chooses_naming_both_and_installs_neither();
    installs_the_interface_the_setting_chooses();
    installs_the_interface_and_no_host_item_when_no_plugin_is_enabled();
    installs_the_host_of_an_enabled_plugin_s_language_and_no_other();
    acquires_the_javascript_runtime_and_its_host_for_a_javascript_plugin();
    answers_malformed_for_an_argument_with_no_usable_places();
    two_concurrent_installs_end_with_one_consistent_registry_and_cache(self_path(argv[0]));
    expect_user_path_unchanged(&guard);
    return check_summary("install_ecosystem_test");
}
