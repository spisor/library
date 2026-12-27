mkdir -p /tmp/parts; since=$(date +%s)
bash trace.sh start || exit 3
B=$(dirname "$(find "$PWD/build" -name session_repair_test -type f | head -1)")
W=$(dirname "$(find "$PWD/build" -name "CTestTestfile.cmake" -path "*host/test/CTest*" | head -1)")
ROOT=$PWD
end=$(( $(date +%s) + ${MINUTES:-80} * 60 ))
lane() {
  n=$1; name=$2; shift 2; k=0; cd "$W"
  while [ "$(date +%s)" -lt $end ]; do
    k=$((k+1)); s=$(date +%s)
    HOME=/tmp/who/home$n; mkdir -p $HOME
    "$@" > /tmp/who/$n-$k.out 2> /tmp/who/$n-$k.err; c=$?
    [ $name != late ] || mv /tmp/parts/now /tmp/parts/$k.parts
    echo "$name $n-$k exit $c $s $(( $(date +%s) - s )) s load $(tail -1 /tmp/who/memory.txt | cut -d' ' -f4-)"
    grep "comes in late" /tmp/who/$n-$k.out | sed "s/^/$name $n-$k: /"
    sed -n "/^SEEN/p;/^SAID/,/^the anchor was/p" /tmp/who/$n-$k.out | sed "s/^/$name $n-$k: /"
    [ $c -eq 0 ] || cat /tmp/who/$n-$k.err /tmp/who/$n-$k.out | sed "s/^/RED $name $n-$k: /"
  done
}
lane 1 whole "$B/session_repair_test" > /tmp/who/lane1.txt & L="$!"
lane 2 late "$B/session_keeper_test" late > /tmp/who/lane2.txt & L="$L $!"
lane 3 shapes "$B/session_repair_test" shapes_1 > /tmp/who/lane3.txt & L="$L $!"
wait $L
sleep 5
cat /tmp/who/lane?.txt
red=$(cat /tmp/who/lane?.txt | grep ' exit ' | grep -vc ' exit 0 ')
echo "=== runs $(cat /tmp/who/lane?.txt | grep -c ' exit ') red $red"
bash "$ROOT/trace.sh" show
python3 "$ROOT/parts.py" /tmp/parts/*.parts
python3 "$ROOT/reports.py" $since
[ "$red" -eq 0 ]
