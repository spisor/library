set -u
bad=0
expect_red() {
    name=$1
    shift
    if "$@" > red.txt 2>&1; then echo "NOT RED: $name"; bad=1; else echo "red as it should be: $name"; fi
    cat red.txt
}
keeper=$(find build -name session_keeper_test -type f)
caller=$(find build -name session_caller_test -type f)
sed -i 's/^#define STAMP_MILLISECONDS 5000u/#define STAMP_MILLISECONDS 600000u/' host/src/own_run.c
sed -i 's/caller->asks_to_stop(caller->context, wait)/caller->asks_to_stop(caller->context, wait) \&\& 0/' host/src/session_caller.c
git diff -- host/src
[ "$(git diff --name-only -- host/src | wc -l)" = 2 ] || { echo "the lines to change were not found"; exit 1; }
cmake --build build --config Debug -j "$(getconf _NPROCESSORS_ONLN)" --target spisor_host session_keeper_test session_caller_test || exit 1
expect_red "a run is stamped while its session opens" "$keeper" hanging
expect_red "a stop ends each wait" "$caller"
exit $bad
