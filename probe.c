#define _DARWIN_C_SOURCE
#define _GNU_SOURCE
#include <dlfcn.h>
#include <stdio.h>
#include <string.h>
#if defined(__APPLE__)
#include <mach-o/dyld.h>
#include <mach-o/loader.h>
#else
#include <link.h>
#endif
int __asan_address_is_poisoned(void const volatile *address);
static char *base;
static size_t extent;
static const char *wanted;
#if defined(__APPLE__)
static void measure(void) {
    for (uint32_t at = 0; at < _dyld_image_count(); at++) {
        const char *name = _dyld_get_image_name(at);
        if (strstr(name, strrchr(wanted, '/') + 1) != NULL) {
            const struct mach_header_64 *header = (const void *)_dyld_get_image_header(at);
            const char *next = (const char *)(header + 1);
            base = (char *)(size_t)header;
            for (uint32_t c = 0; c < header->ncmds; c++) {
                const struct load_command *command = (const void *)next;
                const struct segment_command_64 *segment = (const void *)next;
                if (command->cmd == LC_SEGMENT_64 && strcmp(segment->segname, "__LINKEDIT") != 0 &&
                    segment->vmaddr + segment->vmsize > extent) {
                    extent = segment->vmaddr + segment->vmsize;
                }
                next += command->cmdsize;
            }
        }
    }
}
#else
static int each(struct dl_phdr_info *info, size_t size, void *data) {
    (void)size;
    (void)data;
    if (strcmp(info->dlpi_name, wanted) == 0) {
        base = (char *)info->dlpi_addr;
        for (int at = 0; at < info->dlpi_phnum; at++) {
            size_t end = info->dlpi_phdr[at].p_vaddr + info->dlpi_phdr[at].p_memsz;
            extent = info->dlpi_phdr[at].p_type == PT_LOAD && end > extent ? end : extent;
        }
    }
    return 0;
}
static void measure(void) {
    dl_iterate_phdr(each, NULL);
}
#endif
static size_t poisoned(void) {
    size_t count = 0;
    for (size_t at = 0; at < extent; at += 8) {
        count += __asan_address_is_poisoned(base + at) != 0;
    }
    return count;
}
int main(int count, char **arguments) {
    (void)count;
    wanted = arguments[1];
    for (int time = 0; time < 3; time++) {
        void *library = dlopen(wanted, RTLD_NOW | RTLD_LOCAL);
        if (library == NULL) {
            printf("%s\n", dlerror());
            return 1;
        }
        extent = 0;
        measure();
        size_t loaded = poisoned();
        dlclose(library);
        void *still = dlopen(wanted, RTLD_NOW | RTLD_LOCAL | RTLD_NOLOAD);
        printf("%p + %zu: %zu poisoned while loaded, %zu after the close, %s\n", (void *)base, extent, loaded, poisoned(),
               still == NULL ? "unloaded" : "still loaded");
    }
    return 0;
}
