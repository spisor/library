#include "described_checks.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include <weivel/contracts.h>
#include <weivel/library.h>

#include "erased_calls.h"

#ifdef _WIN32
#include <windows.h>
#else
#include <dlfcn.h>
#endif

typedef void (*exported_function)(void);
typedef const char *(*text_function)(void);
typedef const void *(*definition_function)(void);

#ifdef _WIN32
typedef HMODULE library_handle;

static library_handle load_library(const char *path) {
    return LoadLibraryA(path);
}

static exported_function symbol_of(library_handle library, const char *symbol) {
    return (exported_function)GetProcAddress(library, symbol);
}

static void unload_library(library_handle library) {
    FreeLibrary(library);
}
#else
typedef void *library_handle;

static library_handle load_library(const char *path) {
    return dlopen(path, RTLD_NOW | RTLD_LOCAL);
}

static exported_function symbol_of(library_handle library, const char *symbol) {
    void *address = dlsym(library, symbol);
    exported_function function = NULL;
    if (address != NULL) {
        memcpy(&function, &address, sizeof function);
    }
    return function;
}

static void unload_library(library_handle library) {
    dlclose(library);
}
#endif

static char *read_file(const char *path, size_t *length) {
    FILE *file = fopen(path, "rb");
    char *text = NULL;
    long end;
    if (file == NULL) {
        return NULL;
    }
    if (fseek(file, 0, SEEK_END) == 0 && (end = ftell(file)) >= 0 && fseek(file, 0, SEEK_SET) == 0) {
        text = malloc((size_t)end + 1);
        if (text != NULL && fread(text, 1, (size_t)end, file) != (size_t)end) {
            free(text);
            text = NULL;
        }
        *length = (size_t)end;
    }
    fclose(file);
    return text;
}

static int read_declaration(const char *path, weivel_standard_library *declaration) {
    size_t length = 0;
    char *text = read_file(path, &length);
    weivel_standard_refusal refusal = WEIVEL_INIT(weivel_standard_refusal);
    weivel_status status;
    if (text == NULL) {
        fprintf(stderr, "could not read %s\n", path);
        return 0;
    }
    status = weivel_standard_read_library(text, length, declaration, &refusal);
    free(text);
    if (status != WEIVEL_STATUS_OK) {
        fprintf(stderr, "%s is refused at \"%s\": %s\n", path, refusal.path == NULL ? "" : refusal.path,
                refusal.detail == NULL ? "" : refusal.detail);
        weivel_standard_refusal_release(&refusal);
        return 0;
    }
    return 1;
}

SPISOR_CALLS_THROUGH_ERASED_TYPES
static const char *text_of(text_function answer_text) {
    return answer_text();
}

SPISOR_CALLS_THROUGH_ERASED_TYPES
static const void *definition_of(definition_function define) {
    return define();
}

/** Prints a refusal under what was refused, and frees it; answers 0. */
static int print_refused(const char *what, weivel_standard_refusal *refusal) {
    fprintf(stderr, "%s is refused at \"%s\": %s\n", what, refusal->path == NULL ? "" : refusal->path,
            refusal->detail == NULL ? "" : refusal->detail);
    weivel_standard_refusal_release(refusal);
    return 0;
}

/** The contracts the library carries, held to its declaration; NULL, the reason printed, when they do not agree. */
static weivel_standard_contracts *read_contracts(library_handle library, const weivel_standard_library *declaration) {
    text_function answer_text =
        declaration->described_by == NULL ? NULL : (text_function)symbol_of(library, declaration->described_by);
    const char *text = answer_text == NULL ? NULL : text_of(answer_text);
    weivel_standard_refusal refusal = WEIVEL_INIT(weivel_standard_refusal);
    weivel_standard_contracts *contracts = NULL;
    if (text == NULL) {
        fprintf(stderr, "the library carries no text of its contracts\n");
        return NULL;
    }
    if (weivel_standard_read_contracts(text, strlen(text), &contracts, &refusal) != WEIVEL_STATUS_OK ||
        weivel_standard_library_check(declaration, contracts, &refusal) != WEIVEL_STATUS_OK) {
        print_refused("the library's text", &refusal);
        weivel_standard_contracts_release(contracts);
        return NULL;
    }
    return contracts;
}

/** Fills `found` for one service; 0, the reason printed, when the function its text names answers no definition. */
static int described_definition_of(library_handle library, const weivel_standard_contract *contract,
                                   spisor_described_definition *found) {
    definition_function define = (definition_function)symbol_of(library, contract->answered_by);
    found->description = contract->description;
    found->definition = define == NULL ? NULL : definition_of(define);
    if (found->definition == NULL) {
        fprintf(stderr, "service %s: %s is not exported or answers no definition\n", contract->id,
                contract->answered_by);
    }
    return found->definition != NULL;
}

static size_t check_contracts(library_handle library, const weivel_standard_library *declaration,
                              const weivel_standard_contracts *contracts, spisor_described_check check) {
    spisor_described_definition *definitions = calloc(declaration->service_count + 1, sizeof *definitions);
    size_t definition_count = 0;
    size_t failures = 0;
    if (definitions == NULL) {
        fprintf(stderr, "out of memory\n");
        return 1;
    }
    for (size_t index = 0; index < declaration->service_count; index++) {
        const weivel_standard_library_service *service = &declaration->services[index];
        if (service->function_count > 0) {
            continue;
        }
        if (described_definition_of(library, weivel_standard_contract_named(contracts, service->id),
                                    &definitions[definition_count])) {
            definition_count++;
        } else {
            failures++;
        }
    }
    failures += spisor_check_described(definitions, definition_count, check);
    free(definitions);
    return failures;
}

static size_t check_declared(library_handle library, const weivel_standard_library *declaration,
                             spisor_described_check check) {
    weivel_standard_contracts *contracts = read_contracts(library, declaration);
    size_t failures = contracts == NULL ? 1 : check_contracts(library, declaration, contracts, check);
    weivel_standard_contracts_release(contracts);
    return failures;
}

size_t spisor_check_library(const char *library_path, const char *declaration_path, spisor_described_check check) {
    weivel_standard_library declaration = WEIVEL_INIT(weivel_standard_library);
    library_handle library;
    size_t failures;
    if (!read_declaration(declaration_path, &declaration)) {
        return 1;
    }
    library = load_library(library_path);
    if (library == NULL) {
        fprintf(stderr, "could not load %s\n", library_path);
        weivel_standard_library_release(&declaration);
        return 1;
    }
    failures = check_declared(library, &declaration, check);
    unload_library(library);
    weivel_standard_library_release(&declaration);
    return failures;
}
