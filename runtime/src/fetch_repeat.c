#include "fetch_repeat.h"

#include <math.h>
#include <stdio.h>
#include <string.h>

#define RETRY_AFTER "Retry-After"
#define FIRST_PAUSE_MILLISECONDS 1000.0
#define MILLISECONDS_PER_DAY 86400000.0
#define TOO_MANY_REQUESTS 429
#define NOT_IMPLEMENTED 501
#define VERSION_NOT_SUPPORTED 505

const char *const runtime_fetch_repeat_headers[] = {RETRY_AFTER, NULL};

static double first_pause = FIRST_PAUSE_MILLISECONDS;

#ifdef SPISOR_FETCH_TEST_HOOKS
void runtime_fetch_use_first_pause(double milliseconds) {
    first_pause = milliseconds > 0 ? milliseconds : FIRST_PAUSE_MILLISECONDS;
}
#endif

static int is_passing_status(long status) {
    return status == TOO_MANY_REQUESTS ||
           (status >= 500 && status <= 599 && status != NOT_IMPLEMENTED && status != VERSION_NOT_SUPPORTED);
}

/** @implNote download answers a connection that was refused or reset as REFUSED, told from a refused request by its fix. */
static int is_failed_connection(const download_answer *answer) {
    return answer->fix != NULL && strcmp(answer->fix, DOWNLOAD_NETWORK_FIX) == 0 && !answer->host_unresolved;
}

int runtime_fetch_is_passing(const download_answer *answer) {
    switch (answer->outcome) {
    case DOWNLOAD_STATUS:
        return is_passing_status(answer->status);
    case DOWNLOAD_CUT_OFF:
        return answer->cut != DOWNLOAD_CUT_DEADLINE;
    case DOWNLOAD_REFUSED:
        return is_failed_connection(answer);
    default:
        return 0;
    }
}

int runtime_fetch_is_lasting_answer(const download_answer *answer) {
    switch (answer->outcome) {
    case DOWNLOAD_RECEIVED:
    case DOWNLOAD_NOT_MODIFIED:
    case DOWNLOAD_TOO_LARGE:
    case DOWNLOAD_HASH_MISMATCH:
        return 1;
    case DOWNLOAD_STATUS:
        return !is_passing_status(answer->status);
    default:
        return 0;
    }
}

/** The days from 1970-01-01 to a day of the Gregorian calendar, its month counted from 1. */
static double days_since_1970(int year, int month, int day) {
    int years = month <= 2 ? year - 1 : year;
    int months_since_march = (month + 9) % 12;
    int day_of_year = (153 * months_since_march + 2) / 5 + day - 1;
    return 365.0 * years + years / 4 - years / 100 + years / 400 + day_of_year - 719468.0;
}

/** Reads an HTTP date in the one form a server may send, `Wed, 21 Oct 2015 07:28:00 GMT`; 0 for any other text. */
static int read_date(const char *text, double *milliseconds) {
    static const char MONTHS[] = "JanFebMarAprMayJunJulAugSepOctNovDec";
    char name[4];
    int day, year, hour, minute, second;
    int end = 0;
    if (sscanf(text, "%*3[A-Za-z], %2d %3[A-Za-z] %4d %2d:%2d:%2d GMT%n", &day, name, &year, &hour, &minute, &second,
               &end) != 6 || end == 0 || text[end] != 0) {
        return 0;
    }
    const char *month = strlen(name) == 3 ? strstr(MONTHS, name) : NULL;
    if (month == NULL || (month - MONTHS) % 3 != 0) {
        return 0;
    }
    double days = days_since_1970(year, (int)(month - MONTHS) / 3 + 1, day);
    *milliseconds = days * MILLISECONDS_PER_DAY + ((hour * 60.0 + minute) * 60.0 + second) * 1000.0;
    return 1;
}

static double read_seconds(const char *digits) {
    double seconds = 0;
    for (const char *at = digits; *at != 0; at++) {
        seconds = seconds * 10 + (*at - '0');
    }
    return seconds;
}

static double asked_wait(const download_answer *answer, double now_milliseconds) {
    const char *value = answer->header_count > 0 ? answer->header_values[0] : NULL;
    double date;
    if (value == NULL || value[0] == 0) {
        return 0;
    }
    if (value[strspn(value, "0123456789")] == 0) {
        return read_seconds(value) * 1000.0;
    }
    return read_date(value, &date) ? date - now_milliseconds : 0;
}

double runtime_fetch_wait_before_repeat(const download_answer *answer, unsigned requests, double now_milliseconds) {
    double pause = ldexp(first_pause, (int)requests - 1);
    double asked = asked_wait(answer, now_milliseconds);
    return asked > pause ? asked : pause;
}

static runtime_fetch_wait_listener wait_listener;

void runtime_fetch_tell_waits(runtime_fetch_wait_listener listener) {
    wait_listener = listener;
}

void runtime_fetch_say_wait(const char *detail, double milliseconds) {
    if (wait_listener != NULL) {
        wait_listener(detail, (unsigned)ceil(milliseconds / 1000.0));
    }
}
