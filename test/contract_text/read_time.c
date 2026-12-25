#if defined(_MSC_VER)
#define _CRT_SECURE_NO_WARNINGS
#endif

#include <stdio.h>
#include <time.h>

#include "weivel/contracts.h"

/** `read_time <text>` prints how many microseconds the first reading of a text takes in this process. */
int main(int argument_count, char **arguments) {
    static char text[1 << 20];
    weivel_standard_contracts *contracts = NULL;
    struct timespec before;
    struct timespec after;
    weivel_status status;
    size_t length;
    FILE *file = argument_count == 2 ? fopen(arguments[1], "rb") : NULL;
    if (file == NULL) {
        return 2;
    }
    length = fread(text, 1, sizeof text, file);
    fclose(file);
    timespec_get(&before, TIME_UTC);
    status = weivel_standard_read_contracts(text, length, &contracts, NULL);
    timespec_get(&after, TIME_UTC);
    printf("%ld\n", (long)(after.tv_sec - before.tv_sec) * 1000000 + (after.tv_nsec - before.tv_nsec) / 1000);
    weivel_standard_contracts_release(contracts);
    return status == WEIVEL_STATUS_OK ? 0 : 1;
}
