set -u
end=$(( $(date +%s) + 60 * 100 )); pids=""
for l in 1 2 3 4 5 6 7 8; do (n=0; bad=0; while [ $(date +%s) -lt $end ]; do n=$((n + 1)); if ! build/bin/session_repair_test answers > a-$l-$n.txt 2>&1; then bad=$((bad + 1)); echo "== lane $l run $n"; cat a-$l-$n.txt; fi; done; echo "lane $l: $n runs, $bad red") & pids="$pids $!"; done
wait $pids; cat a-*.txt | grep BACK | sort -k3n | tail -8; exit 0
