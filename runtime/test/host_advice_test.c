#include "install_fixture.h"

#include "host_advice.h"

#if defined(_WIN32)
#define EXECUTABLE "spisor-host.exe"
#else
#define EXECUTABLE "spisor-host"
#endif

static void expect_named(const char *fix, const char *executable, const char *expected) {
    char *named = runtime_named_fix(fix, executable);
    check_text(named, expected, fix);
    CHECK(runtime_names_host(fix) == (strcmp(fix, expected) != 0));
    spisor_memory_release(named);
}

static void names_the_program_where_a_command_follows_and_nowhere_else(void) {
    expect_named("run spisor-host update", "/c/host", "run /c/host update");
    expect_named("spisor-host install, then spisor-host status", "/c/host", "/c/host install, then /c/host status");
    expect_named("set spisor-host's interface setting", "/c/host", "set spisor-host's interface setting");
    expect_named("the spisor-host updates", "/c/host", "the spisor-host updates");
    expect_named("/c/host/spisor-host update", "/c/other", "/c/host/spisor-host update");
#if defined(_WIN32)
    expect_named("run spisor-host update", "C:\\a b\\host.exe", "run & \"C:\\a b\\host.exe\" update");
#else
    expect_named("run spisor-host update", "/a b/host", "run '/a b/host' update");
#endif
}

static void names_every_fix_of_a_report(void) {
    cJSON *report = parsed("{\"fix\": \"spisor-host update\", \"rows\": [{\"fix\": \"spisor-host status\", \"id\": "
                           "\"spisor-host update\"}], \"count\": 1}");
    CHECK(runtime_name_every_fix(report, "/c/host"));
    expect_json(report, "{\"fix\": \"/c/host update\", \"rows\": [{\"fix\": \"/c/host status\", \"id\": "
                        "\"spisor-host update\"}], \"count\": 1}", "every fix, and nothing else");
    cJSON_Delete(report);
}

static void place_host(const char *cache, const char *version) {
    char rest[256];
    snprintf(rest, sizeof rest, "bundles/spisor-host/%s/%s/" EXECUTABLE, version, runtime_platform_key());
    write_in(cache, rest, "a program");
}

static void expect_host(const char *cache, const char *version, const char *label) {
    int out_of_memory = 0;
    char *named = runtime_host_to_name(cache, &out_of_memory);
    CHECK(!out_of_memory && (named != NULL) == (version != NULL));
    if (named != NULL && version != NULL && strstr(named, version) == NULL) {
        fprintf(stderr, "%s: expected %s in %s\n", label, version, named);
        check_failures++;
    }
    spisor_memory_release(named);
}

static void names_the_host_in_use_and_else_the_newest(void) {
    install_base base;
    start_install_base(&base, "advice", "which");
    expect_host(base.cache, NULL, "none installed");
    char *fix = runtime_runnable_mend_fix(base.cache);
    check_text(fix, RUNTIME_RELEASE_FIX, "none installed");
    spisor_memory_release(fix);
    place_host(base.cache, "0.9.0");
    place_host(base.cache, "0.10.0");
    write_in(base.cache, "bundles/spisor-host/0.11.0/host.json", "{}");
    expect_host(base.cache, "0.10.0", "no record");
    write_in(base.cache, "hosts/spisor-host.json", "{\"libraries\": {}, \"host\": \"0.9.0\"}");
    expect_host(base.cache, "0.9.0", "the one in use");
    write_in(base.cache, "hosts/spisor-host.json", "");
    expect_host(base.cache, "0.10.0", "a record that cannot be read");
    finish_install_base(&base);
}

int main(void) {
    names_the_program_where_a_command_follows_and_nowhere_else();
    names_every_fix_of_a_report();
    names_the_host_in_use_and_else_the_newest();
    return check_summary("host_advice_test");
}
