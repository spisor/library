program="$PWD/build/bin/Release/session_repair_test.exe"
( while [ ! -e over ]; do ctest --test-dir build -C Release -j 3 -R out_of_memory > load.log 2>&1; done ) &
cd build/host/test
"$program" probe 300 > "$OLDPWD/probe.out" 2> "$OLDPWD/probe.err"
code=$?
cd "$OLDPWD"; touch over
echo "REPEAT code $code, back $(grep -c 'PROBE 1' probe.out), not back $(grep -c 'PROBE 0' probe.out)"
grep PROBE probe.out | sed 's/.*after //; s/ ms.*//' | sort -n | tail -5 | tr '\n' ' '; echo
cut -c1-1500 probe.err | tail -400
exit $code
