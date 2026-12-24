set -u
end=$(( $(date +%s) + 60 * 45 )); runs=0; red=0
for busy in 1 2 3; do (while [ $(date +%s) -lt $end ]; do ctest --test-dir build -C Debug -R out_of_memory_launch_session_joining_once_test > /dev/null 2>&1; done) & done
while [ $(date +%s) -lt $end ]; do
  runs=$((runs + 1)); if build/bin/session_repair_test done-asking > one.txt 2>&1; then echo "done-asking $runs ok: $(grep -o 'joined [0-9]* ms' one.txt)"; else red=$((red + 1)); echo "done-asking $runs RED"; cat one.txt; fi
done
echo "done-asking: $red red of $runs"; [ $red = 0 ]
