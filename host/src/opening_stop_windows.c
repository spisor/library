#include "opening_stop.h"

#include <windows.h>

/** What a shell reads for a program ended by Ctrl+C, as on the other systems. */
#define STOPPED_EXIT_CODE 130
/** A little less than Windows gives a program whose console window was closed. */
#define CLOSING_MILLISECONDS 4500

static volatile LONG asked = 0;

/** @implNote Once this returns for a closed console Windows ends the process, so it leaves the launch time to finish. */
static BOOL WINAPI note_stop(DWORD event) {
    InterlockedExchange(&asked, 1);
    if (event != CTRL_C_EVENT && event != CTRL_BREAK_EVENT) {
        Sleep(CLOSING_MILLISECONDS);
    }
    return TRUE;
}

void host_take_stops(void) {
    SetConsoleCtrlHandler(note_stop, TRUE);
}

void host_outlive_readers(void) {
}

void host_ask_to_stop(void) {
    InterlockedExchange(&asked, 1);
}

int host_stop_code(void) {
    return asked == 0 ? 0 : STOPPED_EXIT_CODE;
}

void host_give_stops_back(void) {
    SetConsoleCtrlHandler(note_stop, FALSE);
}
