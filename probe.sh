set -u
python3 patch.py && cmake --build build --config Release -j $(getconf _NPROCESSORS_ONLN) > rebuilt.log 2>&1 || { grep -A5 "error" rebuilt.log | head -60; exit 1; }
mkdir -p /tmp/wire
end=$(( $(date +%s) + 60 * 45 ))
pids=""
for l in 1 2 3 4; do (n=0; while [ $(date +%s) -lt $end ]; do n=$((n + 1)); build/bin/session_repair_test last_moment > m-$l-$n.txt 2>&1; r=$?; echo "lane $l run $n: $r max $(awk '/PROBE/{if($5>m)m=$5}END{print m}' m-$l-$n.txt)"; if grep -aq "did not become ready" m-$l-$n.txt; then
  cat m-$l-$n.txt; for f in $(grep -l "LAUNCH TIMEOUT waited" /tmp/wire/*.log); do t=$(grep "LAUNCH TIMEOUT waited" $f | head -1 | cut -d. -f1); echo "== launcher $f at $t"; for g in $(find /tmp/wire -name '*.log' -mmin -3); do awk -v t=$t '$1 >= t - 11 && $1 <= t + 1' $g; done | sort | grep -v "PRUNE /\| try_send \| read [0-9]" | cut -c1-900 | head -n 400; done; break; fi; done) & pids="$pids $!"; done
wait $pids
exit 0
