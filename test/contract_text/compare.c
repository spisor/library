/**
 * Holds the text weivel-describe writes of every contract of a library against the descriptions the built library
 * answers, field by field and by fingerprint, and counts how far the largest contract is from the reader's limits.
 */
#include <stdio.h>
#include <string.h>

#include "carried.h"
#include "check.h"
#include "contracts_support.h"
#include "loaded.h"

#include "weivel/wire.h"

typedef const weivel_standard_description *(*description_function)(void);

/** The description of a contract the library makes at run time and exports no function for, or NULL for any other. */
const weivel_standard_description *compare_unexported(const char *id);

typedef struct largest {
    size_t lines;
    const char *of_lines;
    size_t structs;
    const char *of_structs;
} largest;

static const weivel_standard_description *answered_by(void *module, const char *symbol) {
    description_function function = symbol == NULL ? NULL : (description_function)loaded_symbol(module, symbol);
    return function == NULL ? NULL : function();
}

static const weivel_standard_description *compiled_of(const carried_library *library,
                                                      const weivel_standard_contract *contract) {
    const weivel_standard_library *declaration = &library->declaration;
    size_t at;
    for (at = 0; at < declaration->service_count; at++) {
        if (strcmp(declaration->services[at].id, contract->id) == 0) {
            CHECK(contract->table == WEIVEL_STANDARD_CONTRACT_ANSWERED);
            CHECK(contract->answered_by != NULL &&
                  strcmp(contract->answered_by, declaration->services[at].functions[0].symbol) == 0);
            CHECK(contract->revision == declaration->services[at].revision);
            return answered_by(library->module, declaration->descriptions[at]);
        }
    }
    for (at = 0; at < declaration->contract_count; at++) {
        if (strcmp(declaration->contracts[at].capability, contract->id) == 0) {
            CHECK(contract->table == WEIVEL_STANDARD_CONTRACT_PROVIDED_BY_PLUGINS);
            CHECK(contract->revision == declaration->contracts[at].revision);
            return answered_by(library->module, declaration->contracts[at].description);
        }
    }
    CHECK(contract->table == WEIVEL_STANDARD_CONTRACT_MADE_AT_RUN_TIME);
    return compare_unexported(contract->id);
}

static void has_the_same_fingerprint(const char *id, const weivel_standard_description *read,
                                     const weivel_standard_description *compiled) {
    uint8_t of_read[WEIVEL_STANDARD_WIRE_FINGERPRINT_BYTES] = {0};
    uint8_t of_compiled[WEIVEL_STANDARD_WIRE_FINGERPRINT_BYTES] = {1};
    CHECK(weivel_standard_wire_fingerprint(read, of_read, NULL) == WEIVEL_STATUS_OK);
    CHECK(weivel_standard_wire_fingerprint(compiled, of_compiled, NULL) == WEIVEL_STATUS_OK);
    if (memcmp(of_read, of_compiled, sizeof of_read) != 0) {
        fprintf(stderr, "%s: the fingerprint of the text is another than the compiled one's\n", id);
        check_failures++;
    }
}

static size_t lines_of(const weivel_standard_contract *contract) {
    written_text text = {NULL, 0, 0, 0};
    size_t lines = 0;
    size_t at;
    written_contract(&text, contract, NULL, NULL);
    for (at = 0; at < text.length; at++) {
        lines += text.bytes[at] == '\n';
    }
    written_release(&text);
    return lines;
}

static void count(const weivel_standard_contract *contract, largest *most) {
    size_t lines = lines_of(contract);
    size_t structs = contract->description->type_count;
    printf("%s: %lu lines, %lu structs, %lu operations\n", contract->id, (unsigned long)lines, (unsigned long)structs,
           (unsigned long)contract->description->operation_count);
    if (lines > most->lines) {
        most->lines = lines;
        most->of_lines = contract->id;
    }
    if (structs > most->structs) {
        most->structs = structs;
        most->of_structs = contract->id;
    }
}

static void compare(const carried_library *library, const weivel_standard_contract *contract) {
    const weivel_standard_description *compiled = compiled_of(library, contract);
    CHECK(compiled != NULL);
    if (compiled != NULL) {
        CHECK(contracts_same_description(contract->id, contract->description, compiled));
        CHECK(contract->revision == compiled->revision);
        has_the_same_fingerprint(contract->id, contract->description, compiled);
    }
}

static void every_description_is_in_the_text(const weivel_standard_library *declaration,
                                             const weivel_standard_contracts *contracts) {
    size_t at;
    for (at = 0; at < declaration->service_count; at++) {
        CHECK(declaration->descriptions[at] == NULL ||
              weivel_standard_contract_named(contracts, declaration->services[at].id) != NULL);
    }
    for (at = 0; at < declaration->contract_count; at++) {
        CHECK(weivel_standard_contract_named(contracts, declaration->contracts[at].capability) != NULL);
    }
}

static void compare_every_contract(const carried_library *library, const weivel_standard_contracts *contracts) {
    largest most = {0, "", 0, ""};
    size_t total = 0;
    const weivel_standard_contract *all = weivel_standard_contracts_all(contracts, &total);
    size_t at;
    for (at = 0; at < total; at++) {
        compare(library, &all[at]);
        count(&all[at], &most);
    }
    printf("%lu contracts; most lines %lu of 16384 (%s), most structs %lu of 1024 (%s)\n", (unsigned long)total,
           (unsigned long)most.lines, most.of_lines, (unsigned long)most.structs, most.of_structs);
}

int main(int argc, char **argv) {
    carried_library library;
    weivel_standard_contracts *contracts = NULL;
    written_text why = {NULL, 0, 0, 0};
    if (argc != 4) {
        fprintf(stderr, "usage: compare <library> <library.json> <text>\n");
        return 2;
    }
    if (!carried_open(argv[2], argv[1], &library, &why) || !carried_read_file(argv[3], &contracts, &why)) {
        fprintf(stderr, "%s\n", why.bytes == NULL ? "out of memory" : why.bytes);
        return 1;
    }
    every_description_is_in_the_text(&library.declaration, contracts);
    compare_every_contract(&library, contracts);
    weivel_standard_contracts_release(contracts);
    carried_close(&library);
    return check_summary("contract_text_compare");
}
