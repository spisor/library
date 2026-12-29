set -u
begun=$(date +%s)
OLD=6f49592f
ROOT=$PWD
D=/tmp/late; mkdir -p $D
cores=$(getconf _NPROCESSORS_ONLN)
git fetch -q --depth 1 origin "$(cat old.txt)" || exit 3
git worktree add -q --detach $D/old "$(cat old.txt)" || exit 3
mkdir -p $D/old/siblings; cp -R siblings/. $D/old/siblings/
cp host/test/session_keeper_test.c $D/old/host/test/session_keeper_test.c
(cd $D/old && cmake -S . -B build -DCMAKE_BUILD_TYPE=Release && cmake --build build -j $cores) > $D/build.log 2>&1 || { tail -40 $D/build.log; exit 3; }
where() { dirname "$(find "$1/build" -name CTestTestfile.cmake -path '*host/test/CTest*' | head -1)"; }
find_program() { find "$1/build" -name "$2" -type f | head -1; }
sysctl -n machdep.cpu.brand_string hw.ncpu 2>/dev/null; echo "cores $cores old built after $(( $(date +%s) - begun )) s"
end=$(( begun + ${MINUTES:-78} * 60 ))
beside() {
  n=$1; shift; mkdir -p $D/home$n; cd "$(where "$ROOT")"
  while :; do HOME=$D/home$n "$@" > /dev/null 2>&1; done
}
REPAIR=$(find_program "$ROOT" session_repair_test)
beside 1 "$REPAIR" shapes_1 &
[ $cores -lt 3 ] || beside 2 "$REPAIR" endings &
[ $cores -lt 4 ] || beside 3 "$(find_program "$ROOT" out_of_memory_install_operations_test)" &
for n in $(seq $cores); do (while :; do :; done) & (while :; do /usr/bin/true; done) & done
round() {
  tree=$ROOT; [ $1 = new ] || tree=$D/old
  mkdir -p $D/home-$1; cd "$(where "$tree")"; s=$(date +%s)
  HOME=$D/home-$1 "$(find_program "$tree" session_keeper_test)" late > $D/out 2> $D/err; c=$?
  echo "ROUND $k $1 exit $c took $(( $(date +%s) - s )) one $(sed -n 's/^one: answered \([0-9]*\).*/\1/p' $D/out) $(grep '^LATE' $D/out) load $(uptime | sed 's/.*averages*: *//')"
  [ $c -eq 0 ] || grep CHECK $D/err $D/out
}
k=0
while [ "$(date +%s)" -lt $(( end - 60 )) ] || { [ $k -lt 20 ] && [ "$(date +%s)" -lt $(( begun + 55 * 60 )) ]; }; do
  k=$((k+1))
  if [ $((k % 2)) -eq 1 ]; then round old; round new; else round new; round old; fi
done
kill $(jobs -p); wait
exit 0
