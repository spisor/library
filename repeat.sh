# Runs what is asked for over and over and says how each run ended.
set -u
windows=0; exe=build/bin/session_repair_test
[ -f build/bin/Debug/session_repair_test.exe ] && { windows=1; exe=build/bin/Debug/session_repair_test.exe; }
[ $windows = 0 ] && sudo apt-get install -y gdb > /dev/null 2>&1
end=$(( $(date +%s) + 60 * ${1:-25} )); runs=0; red=0
while [ $(date +%s) -lt $end ]; do
  runs=$((runs + 1)); at=$(date +%s)
  if "$exe" alone > alone.txt 2>&1; then echo "alone $runs ok $(( $(date +%s) - at )) s: $(grep -o 'back [0-9]* ms' alone.txt | tr '\n' ' ')"; else red=$((red + 1)); echo "alone $runs RED"; cat alone.txt; fi
done
echo "alone: $red red of $runs"
for turn in 1 2 3; do ctest --test-dir build -C Debug --output-on-failure -R '^host_session_(repair|life)_test$' || red=$((red + 1)); done
echo "all: $red red"; [ $red = 0 ]
