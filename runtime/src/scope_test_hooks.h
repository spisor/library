#ifndef RUNTIME_SCOPE_TEST_HOOKS_H
#define RUNTIME_SCOPE_TEST_HOOKS_H

/**
 * @file
 * Test hooks of a plugin's scope, defined only when RUNTIME_SCOPE_TEST_HOOKS is set, which only the
 * runtime_standard_test_hooks objects do: a test holds one call inside a scope, so the scope's release overlaps it on
 * any machine, and reads in which order the call left and the release returned. One call is held at a time.
 */

/** Holds the next call that enters any scope, once counted in, until runtime_scope_test_let_held_go. */
void runtime_scope_test_hold_next_call(void);

/** Whether the armed call entered its scope and is held, waiting up to `milliseconds` for it. */
int runtime_scope_test_await_held(double milliseconds);

/**
 * Whether the release of the held call's scope is waiting for the calls inside it, waiting up to `milliseconds` for
 * that and no longer once runtime_scope_test_release_returned said the release returned.
 */
int runtime_scope_test_await_release_waiting(double milliseconds);

/** Tells the hooks the test's release of the held call's scope returned. */
void runtime_scope_test_release_returned(void);

/** Lets the held call go on. */
void runtime_scope_test_let_held_go(void);

/**
 * Makes the route be asked for a url of this machine too, so a test of the route itself can send to a loopback server; 0
 * restores the rule.
 */
void runtime_scope_test_route_every_url(int routed);

/** Whether the held call has left its scope. */
int runtime_scope_test_held_call_left(void);

/**
 * Holds every http transfer from now on where it is over and its thread about to say so, until they are let go, so a
 * test sees what does not wait for one.
 */
void runtime_scope_test_hold_ending_transfers(void);

void runtime_scope_test_let_ending_transfers_go(void);

/**
 * Holds every http transfer from now on where it judges a redirect, before its head and deaf to a cancel as in a name
 * lookup nobody answers, until they are let go.
 */
void runtime_scope_test_hold_redirects(void);

void runtime_scope_test_let_redirects_go(void);

#endif
