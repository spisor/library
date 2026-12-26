set -u
bad=0
run() { echo "== $*"; "$@" || bad=1; }
child=$(find build -name cli_child_test -type f)
program=$(find build -name program_test -type f)
for round in 1 2 3 4 5; do
    run "$child"
    run "$program" a_signal_is_left_to_the_program
done
run ctest --test-dir build --output-on-failure -C Debug -R '^(cli_child_test|cli_quiet_run_test|cli_child_console_test|environment_test|answer_test|program_test_.*)$'
exit $bad
