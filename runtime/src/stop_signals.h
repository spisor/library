#ifndef RUNTIME_STOP_SIGNALS_H
#define RUNTIME_STOP_SIGNALS_H

/**
 * @file
 * The platform's terminate signals (SIGTERM and SIGINT, on Windows the control events for Ctrl+C and Ctrl+Break), heard
 * beside the program, which is asked to stop by them and tells the library only once its plugins left.
 */

/**
 * Counts them from now on, from 0; answers 0 when the system gives nothing to wait for them with, and counts none then.
 * Each is heard by whoever heard it before too; on POSIX one the program ignores or is ended by is left alone, as that
 * asks it for no stop. A handler set later in place of this one has to call the one it replaced: where it does not,
 * none is counted any more, in later runs of the process either, and a run's time to leave begins only with its stop.
 */
int runtime_hear_stop_signals(void);

/** How many were heard. */
long runtime_stop_signals(void);

/** Counts them no longer, and hands each back to whoever heard it before. */
void runtime_forget_stop_signals(void);

/** Counts one, as its handler does. */
void runtime_count_stop_signal(void);

/**
 * Waits for one that was heard, or for runtime_end_stop_signal_wait, since the last such wait returned; it may return
 * for neither, so a caller looks again. One thread at a time waits.
 */
void runtime_await_stop_signal(void);

/** Ends the wait of runtime_await_stop_signal, or its next one when none waits. */
void runtime_end_stop_signal_wait(void);

#endif
