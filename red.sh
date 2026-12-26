set -u
bad=0
expect_red() {
    name=$1
    shift
    if "$@" > red.txt 2>&1; then echo "NOT RED: $name"; bad=1; else echo "red as it should be: $name"; fi
    cat red.txt
}
child=$(find build -name cli_child_test -type f)
program=$(find build -name program_test -type f)
sed -i 's/int flags = POSIX_SPAWN_SETSIGMASK | /int flags = /' src/spawn_posix.c
sed -i '/pthread_sigmask(SIG_SETMASK, spisor_start_signals(), &before);/d; /^cJSON \*cli_replace_process/,/^}/{/sigset_t before;/d;/pthread_sigmask(SIG_SETMASK, &before, NULL);/d}' cli/child_posix.c
sed -i '/^int runtime_thread_start_beside_signals/,/^}/s/sigfillset(&every)/sigemptyset(\&every)/' runtime/src/thread.c
git diff --stat -- src runtime cli
[ "$(git diff --name-only -- src runtime cli | wc -l)" = 3 ] || { echo "the lines to take out were not found"; exit 1; }
cmake --build build --config Debug -j "$(getconf _NPROCESSORS_ONLN)" --target cli_child_test program_test || exit 1
expect_red "a child of a thread that takes no signal" "$child" mask
expect_red "a signal taken by the frame's own thread" "$program" a_signal_is_left_to_the_program
exit $bad
