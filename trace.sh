# trace.sh start|show: records on a mac who ends by what; start answers 3 when a recorder misses a program that was ended.
[ "$(uname)" = Darwin ] || exit 0
D=/tmp/who
# eslogger is silent about its own process group, so it gets one of its own; it writes in blocks, so what it saw is out only once later ends have filled one
seen() {
  sh -c 'echo $$ > /tmp/who/mark.txt; kill -9 $$; :'; mark=$(cat $D/mark.txt)
  for turn in $(seq 40); do
    for n in $(seq 50); do /usr/bin/true; done
    grep -q " $mark ppid .* signal 9" $D/ends.txt && return 0
    sleep 1
  done
  return 1
}
start() {
  mkdir -p $D; chmod 777 $D
  cat > $D/watch.d <<'W'
#pragma D option quiet
#pragma D option bufsize=16m
#pragma D option switchrate=20hz
proc:::signal-send /args[2] == 9/ { printf("%d.%06d SEND 9 by %s %d ppid %d to %s %d ppid %d group %d\n", walltimestamp / 1000000000, (walltimestamp % 1000000000) / 1000, execname, pid, ppid, args[1]->pr_fname, args[1]->pr_pid, args[1]->pr_ppid, args[1]->pr_pgid); }
proc:::exec-failure { printf("%d.%06d EXECFAIL %s %d ppid %d error %d\n", walltimestamp / 1000000000, (walltimestamp % 1000000000) / 1000, execname, pid, ppid, arg0); }
W
  cat > $D/ends.py <<'P'
import json, sys
for line in sys.stdin:
    try:
        seen = json.loads(line)
        stat = seen["event"]["exit"]["stat"]
        process = seen["process"]
        if stat & 0x7f:
            print(seen["time"], "END", process["executable"]["path"].rsplit("/", 1)[-1], process["audit_token"]["pid"],
                  "ppid", process["ppid"], "signal", stat & 0x7f, flush=True)
    except Exception as problem:
        print("unread", repr(problem), line[:300], flush=True)
P
  sudo -n log stream --style compact --predicate 'process == "kernel" OR process == "amfid"' > $D/system.txt 2>&1 &
  sudo -n dtrace -s $D/watch.d > $D/dtrace.txt 2> $D/dtrace.err &
  (perl -e 'setpgrp(0, 0); exec @ARGV' sudo -n eslogger exit 2> $D/ends.err | python3 $D/ends.py > $D/ends.txt 2>&1) &
  (while :; do echo "$(date +%s) free $(sysctl -n kern.memorystatus_level) load $(sysctl -n vm.loadavg)"; sleep 5; done) > $D/memory.txt 2>&1 &
  sleep 8
  for turn in 1 2 3; do sh -c 'echo $$ >> /tmp/who/own.txt; kill -9 $$; :'; sleep 1; done
  seen; echo "a mark was seen: $? after $turn turns"
  for id in $(cat $D/own.txt); do
    echo "own $id: dtrace send $(grep -c "SEND 9 .* to [^ ]* $id " $D/dtrace.txt) system [$(grep " $id ppid" $D/ends.txt | cut -d' ' -f2-)]"
  done
  echo "dtrace.err: $(head -c 300 $D/dtrace.err) ends.err: $(head -c 300 $D/ends.err)"; head -3 $D/ends.txt
  id=$(tail -1 $D/own.txt)
  if ! grep -q "SEND 9 .* $id ppid" $D/dtrace.txt || ! grep -q " $id ppid .* signal 9" $D/ends.txt; then
    echo "=== THE RECORDER IS BLIND"; sudo -n dtrace -l -P proc | head -30; return 3
  fi
  echo "=== the recorder sees"
}
show() {
  seen; echo "=== the last mark was seen: $?"; sudo -n pkill -INT dtrace; sleep 3
  own="host|session|keeping|fixture|spisor|_test"
  echo "=== memory lowest $(awk '{print $3}' $D/memory.txt | sort -n | head -1) highest load $(awk '{print $6}' $D/memory.txt | sort -n | tail -1)"
  echo "=== who sends 9 to whom"; grep "SEND 9" $D/dtrace.txt | awk '{print "by", $5, "to", $10}' | grep -E "$own" | sort | uniq -c | sort -rn | head -40
  echo "=== ends by a signal, as the system says"; grep " END " $D/ends.txt | awk '{print $3, $NF}' | grep -E "$own" | sort | uniq -c | sort -rn | head -40
  echo "=== ended by 9 though nobody sent it"
  awk 'NR == FNR {if (/SEND 9/) sent[$11] = 1; next} / END / && $NF == 9 && !($4 in sent) {print}' $D/dtrace.txt $D/ends.txt | grep -E "$own" | head -40
  echo "=== 9 to a launch or an application"; grep "SEND 9" $D/dtrace.txt | grep -E "to (fixture-app|spisor-host)" | grep -v "by session_keeper" | head -40
  echo "=== exec failures"; grep EXECFAIL $D/dtrace.txt | grep -E "$own" | awk '{print $3, $NF}' | sort | uniq -c | sort -rn | head
  echo "=== unread $(grep -c unread $D/ends.txt)"
}
"$1"
