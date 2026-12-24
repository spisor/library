set -u
python3 patch_wire.py && cmake --build build --config Debug -j $(nproc) > rebuilt.log 2>&1 || { tail -40 rebuilt.log; exit 1; }
mkdir -p /tmp/wire
end=$(( $(date +%s) + 60 * 40 ))
for b in 1; do (while [ $(date +%s) -lt $end ]; do timeout 60 sh -c 'while :; do :; done'; done) & done
pids=""
for l in 1 2 3 4 5 6 7 8; do (n=0; while [ $(date +%s) -lt $end ]; do n=$((n + 1)); build/bin/session_keeper_test openings 240000 > open-$l-$n.txt 2>&1; echo "lane $l run $n: $? $(grep -a 'PROBE .* openings' open-$l-$n.txt)"; if grep -aq "PROBE turn" open-$l-$n.txt; then
  cat open-$l-$n.txt; for p in $(grep -ao "provider [0-9]* application [0-9]*" open-$l-$n.txt | tr -dc '0-9 '); do echo "== wire $p"; cat /tmp/wire/$p.log; done; exit 0; fi; if [ $n -ge 1 ] && ! grep -aq "0 checks failed\|checks passed" open-$l-$n.txt; then tail -n 5 open-$l-$n.txt | cut -c1-300; fi; done) & pids="$pids $!"; done
wait $pids
exit 0
