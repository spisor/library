mkdir -p /tmp/who; chmod 777 /tmp/who
sudo -n log stream --style compact --predicate 'process == "kernel" OR process == "amfid" OR process == "syspolicyd"' > /tmp/who/system.txt 2>&1 &
cat > /tmp/who/watch.d <<'D'
#pragma D option quiet
#pragma D option bufsize=16m
#pragma D option switchrate=20hz
proc:::signal-send /args[2] == 9/ { printf("%d.%06d SEND 9 by %s %d ppid %d to %s %d ppid %d group %d\n", walltimestamp / 1000000000, (walltimestamp % 1000000000) / 1000, execname, pid, ppid, args[1]->pr_fname, args[1]->pr_pid, args[1]->pr_ppid, args[1]->pr_pgid); }
proc:::exit /args[0] == 2 || args[0] == 3/ { printf("%d.%06d EXIT %s %d ppid %d reason %d\n", walltimestamp / 1000000000, (walltimestamp % 1000000000) / 1000, execname, pid, ppid, args[0]); ustack(8); }
proc:::exec-failure { printf("%d.%06d EXECFAIL %s %d ppid %d error %d\n", walltimestamp / 1000000000, (walltimestamp % 1000000000) / 1000, execname, pid, ppid, args[0]); }
D
sudo -n dtrace -s /tmp/who/watch.d > /tmp/who/dtrace.txt 2>/tmp/who/dtrace.err &
(while :; do echo "$(date +%s) free $(sysctl -n kern.memorystatus_level) load $(sysctl -n vm.loadavg) next id $(sh -c 'echo $$')"; sleep 5; done) > /tmp/who/memory.txt 2>&1 &
sleep 5; echo "dtrace.err: $(head -c 600 /tmp/who/dtrace.err)"
B=$(dirname "$(find "$PWD/build" -name session_repair_test -type f | head -1)")
W=$(dirname "$(find "$PWD/build" -name "CTestTestfile.cmake" -path "*host/test/CTest*" | head -1)")
end=$(( $(date +%s) + ${MINUTES:-78} * 60 ))
lane() {
  n=$1; name=$2; shift 2; k=0; cd "$W"
  while [ "$(date +%s)" -lt $end ]; do
    k=$((k+1)); s=$(date +%s)
    HOME=/tmp/who/home$n; mkdir -p $HOME
    "$@" > /tmp/who/$n-$k.out 2> /tmp/who/$n-$k.err; c=$?
    echo "$name $n-$k exit $c $s $(( $(date +%s) - s )) s"
    [ $c -eq 0 ] || sed "s/^/RED $name $n-$k: /" /tmp/who/$n-$k.err
  done
}
lane 1 updating "$B/session_repair_test" updating > /tmp/who/lane1.txt & L="$!"
lane 2 updating "$B/session_repair_test" updating > /tmp/who/lane2.txt & L="$L $!"
lane 3 keeper "$B/session_keeper_test" > /tmp/who/lane3.txt & L="$L $!"
lane 4 shapes "$B/session_repair_test" shapes_1 > /tmp/who/lane4.txt & L="$L $!"
# Has the ids go round, so one given out again meets whoever still holds the old.
(while [ "$(date +%s)" -lt $end ]; do i=0; while [ $i -lt 500 ]; do /usr/bin/true; i=$((i+1)); done; done) & L="$L $!"
wait $L
sleep 3
cat /tmp/who/lane?.txt
echo "=== runs $(cat /tmp/who/lane?.txt | grep -c ' exit ') red $(cat /tmp/who/lane?.txt | grep ' exit ' | grep -vc 'exit 0')"
echo "=== ids went round $(awk '{ if ($NF + 0 < last) n++; last = $NF + 0 } END { print n + 0 }' /tmp/who/memory.txt) times; load $(tail -1 /tmp/who/memory.txt); lowest free $(awk '{print $3}' /tmp/who/memory.txt | sort -n | head -1)"
echo "=== who sends 9 to whom"; grep "SEND 9" /tmp/who/dtrace.txt | awk '{print "by", $5, "to", $10}' | sort | uniq -c | sort -rn | head -40
echo "=== who ends by a signal"; grep " EXIT " /tmp/who/dtrace.txt | awk '{print $3}' | sort | uniq -c | sort -rn | head -20
echo "=== where our code sends it"; grep "^[0-9.]* kill" /tmp/who/kills.txt | sed -E 's/^[0-9.]+ kill by [0-9]+ \(([^,]*), parent [0-9]+\) target (-?)[0-9]+ (signal [0-9]+).* at (.*) image .*\/([^\/]*)$/\1 \2target \3 at \4 image \5/; s/^[0-9.]+ kill by [0-9]+ /raw /' | sed -E 's/target [0-9]+/target/' | sort | uniq -c | sort -rn | head -40
echo "=== exec failures"; grep EXECFAIL /tmp/who/dtrace.txt | awk '{print $3, $NF}' | sort | uniq -c | sort -rn | head
echo "=== killed programs"; grep "WAS KILLED\|child of cli ended" /tmp/who/kills.txt | tail -40
grep "WAS KILLED\|child of cli ended" /tmp/who/kills.txt | tail -10 | while read t rest; do
  echo "=== around $t"; p=$(echo "$rest" | sed 's/.* target \([0-9-]*\) .*/\1/')
  awk -v t="$t" '$1 > t - 1.5 && $1 < t + 0.3' /tmp/who/kills.txt | tail -30
  awk -v t="$t" '$1 > t - 1.5 && $1 < t + 0.3 && /SEND|EXIT|EXECFAIL/' /tmp/who/dtrace.txt | tail -30
  [ "$p" = 0 ] || grep -A9 -w "$p" /tmp/who/dtrace.txt | tail -30
  [ "$p" = 0 ] || grep -w "$p" /tmp/who/system.txt | tail -20 | cut -c1-300
done
echo "=== system words"; grep -iE "killing|jetsam|memorystatus|SIGKILL|invalid page|exec_|load code signature|denied|proc_exit" /tmp/who/system.txt | grep -v "log stream" | cut -c25-260 | sed -E 's/[0-9a-f]{3,}/N/g' | sort | uniq -c | sort -rn | head -30
echo "=== reports"; find /Library/Logs/DiagnosticReports ~/Library/Logs/DiagnosticReports /Users/runner/Library/Logs/DiagnosticReports -newer /tmp/who/watch.d -type f 2>/dev/null | sort -u | head -20
[ "$(cat /tmp/who/lane?.txt | grep ' exit ' | grep -vc 'exit 0')" -eq 0 ]
