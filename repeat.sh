set -u
end=$(( $(date +%s) + 60 * 35 ))
(while [ $(date +%s) -lt $end ]; do timeout 60 sh -c 'while :; do :; done'; done) &
pids=""
for l in 1 2 3 4 5 6; do (n=0; bad=0; while [ $(date +%s) -lt $end ]; do n=$((n + 1)); if ! build/bin/session_keeper_test provider > r-$l-$n.txt 2>&1; then bad=$((bad + 1)); cat r-$l-$n.txt; fi; done; echo "lane $l: $n runs, $bad red") & pids="$pids $!"; done
wait $pids
! grep -L "all checks passed" r-*.txt | grep .
