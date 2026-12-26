/**
 * The program of an invented native host: `register_probe register --result <file>` writes what PROBE_ANSWER holds to
 * the file, or without it that the application it is for is missing, and ends with 0.
 */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#define MISSING "{\"missing\": {\"message\": \"no Quill was found\", \"fix\": \"install Quill\"}}"

int main(int count, char **arguments) {
    if (count != 4 || strcmp(arguments[1], "register") != 0 || strcmp(arguments[2], "--result") != 0) {
        return 64;
    }
    const char *answer = getenv("PROBE_ANSWER");
    FILE *result = fopen(arguments[3], "wb");
    if (result == NULL) {
        return 65;
    }
    fputs(answer == NULL ? MISSING : answer, result);
    return fclose(result) == 0 ? 0 : 66;
}
