mkdir -p /tmp/who; chmod 777 /tmp/who
sw_vers; sysctl hw.memsize hw.ncpu; csrutil status; ulimit -u; sysctl kern.maxproc kern.maxprocperuid
sudo -n true && echo "sudo works"
sudo -n log stream --style compact --predicate 'process == "kernel" OR process == "amfid" OR process == "syspolicyd"' > /tmp/who/system.txt 2>&1 &
sudo -n eslogger signal > /tmp/who/signals.txt 2>/tmp/who/signals.err &
sudo -n dtrace -qn 'proc:::signal-send /args[2] == 9/ { printf("%d %s(%d) sends 9 to %s(%d)\n", walltimestamp, execname, pid, args[1]->pr_fname, args[1]->pr_pid); }' > /tmp/who/dtrace.txt 2>/tmp/who/dtrace.err &
(while :; do echo "$(date +%s) $(sysctl -n kern.memorystatus_level) $(uptime | sed 's/.*averages: //') $(sysctl -n vm.swapusage)"; sleep 5; done) > /tmp/who/memory.txt 2>&1 &
sleep 5; echo "signals.err: $(head -c 400 /tmp/who/signals.err)"; echo "dtrace.err: $(head -c 400 /tmp/who/dtrace.err)"; wc -c /tmp/who/*
T=$(find "$PWD/build" -name session_repair_test -type f | head -1); echo "$T"
end=$(( $(date +%s) + ${MINUTES:-60} * 60 ))
lane() {
  k=0
  while [ "$(date +%s)" -lt $end ]; do
    k=$((k+1)); s=$(date +%s)
    HOME=/tmp/who/home$1; mkdir -p $HOME
    "$T" updating > /tmp/who/$1-$k.out 2> /tmp/who/$1-$k.err; c=$?
    echo "$1-$k exit $c $s $(( $(date +%s) - s )) s"
    [ $c -eq 0 ] || sed "s/^/RED $1-$k: /" /tmp/who/$1-$k.err
  done
}
cd "$(dirname "$T")"
for n in $(seq ${LANES:-5}); do lane $n > /tmp/who/lane$n.txt & lanes="$lanes $!"; done
wait $lanes
cat /tmp/who/lane*.txt
echo "=== runs $(cat /tmp/who/lane*.txt | grep -c ' exit ') red $(cat /tmp/who/lane*.txt | grep ' exit ' | grep -vc 'exit 0')"
echo "=== killed programs"; grep "WAS KILLED\|child of cli ended" /tmp/who/kills.txt | tail -40
grep "WAS KILLED" /tmp/who/kills.txt | tail -8 | while read t rest; do
  echo "=== around $t"; p=$(echo "$rest" | sed 's/.*target \([0-9]*\) .*/\1/')
  awk -v t="$t" '$1 > t - 1.5 && $1 < t + 0.5' /tmp/who/kills.txt | tail -40
  grep -w "$p" /tmp/who/system.txt | tail -20
  grep -w "$p" /tmp/who/dtrace.txt | tail
  grep "\"pid\":$p[,}]" /tmp/who/signals.txt | tail -5 | cut -c1-1500
done
echo "=== system words"; grep -iE "CODE SIGNING|codesign|killing|jetsam|memorystatus|SIGKILL|invalid page|AMFI" /tmp/who/system.txt | grep -v "log stream" | tail -60 | cut -c1-300
echo "=== reports"; ls -t ~/Library/Logs/DiagnosticReports /Library/Logs/DiagnosticReports 2>/dev/null | head -20
for r in $(ls -t /Users/runner/Library/Logs/DiagnosticReports/*.ips 2>/dev/null | head -4); do echo "--- $r"; head -c 3500 "$r"; echo; done
echo "=== memory"; awk 'NR%24==1' /tmp/who/memory.txt | tail -40
[ "$(cat /tmp/who/lane*.txt | grep ' exit ' | grep -vc 'exit 0')" -eq 0 ]
