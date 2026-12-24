set -u
python3 patch_wire.py && cmake --build build --config Debug -j $(nproc) > rebuilt.log 2>&1 || { tail -40 rebuilt.log; exit 1; }
mkdir -p /tmp/wire
end=$(( $(date +%s) + 60 * 30 ))
for b in 1; do (while [ $(date +%s) -lt $end ]; do timeout 60 sh -c 'while :; do :; done'; done) & done
pids=""
for l in 1 2 3 4 5 6 7 8; do (n=0; while [ $(date +%s) -lt $end ]; do n=$((n + 1)); if [ $l -le 4 ]; then build/bin/session_keeper_test openings 240000; else build/bin/session_keeper_test provider; fi > open-$l-$n.txt 2>&1; echo "lane $l run $n: $? $(grep -a 'PROBE .* openings' open-$l-$n.txt)"; if grep -aq "PROBE turn\|not 2 runs" open-$l-$n.txt; then
  cat open-$l-$n.txt; s=$(grep -l "SAYS The run ends: started refused" $(find /tmp/wire -name '*.log' -mmin -4) | head -1); t=$(grep "SAYS The run ends: started refused" $s | head -1 | cut -d. -f1); a=$s; echo "application $a from $t"; for f in $(find /tmp/wire -name '*.log' -mmin -3); do awk -v t=$t '$1 >= t - 3 && $1 <= t + 6' $f | tail -n 80; done | sort | head -n 600; exit 0; fi; if [ $n -ge 1 ] && ! grep -aq "0 checks failed\|checks passed" open-$l-$n.txt; then tail -n 5 open-$l-$n.txt | cut -c1-300; fi; done) & pids="$pids $!"; done
wait $pids
exit 0
