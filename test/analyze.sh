#!/bin/bash
# usage: analyze.sh <tag> [pid]  - summary of out/logcat-<tag>.txt. Without pid: the process with the most "PROBE cyc" lines.
cd "$(dirname "$0")"; f=out/logcat-$1.txt
P=${2:-$(grep -a "PROBE cyc" $f | awk '{print $3}' | sort | uniq -c | sort -rn | head -1 | awk '{print $2}')}
g(){ grep -a -E "^[0-9-]+ [0-9:.]+ +$P +$P " $f; }
echo "== $1 pid=$P"
g | grep -a "PROBE start" | head -1 | sed 's/.*PROBE/PROBE/'
for i in 0 99 100 299 300 499 500 599; do g | grep -a "PROBE cyc iter=$i " | sed 's/.*PROBE/PROBE/'; done
echo "cycles=$(g | grep -a -c 'PROBE cyc') min_used=$(g | grep -a 'PROBE cyc' | sed 's/.*used_refs=\([0-9]*\).*/\1/' | sort -n | head -1) max_used=$(g | grep -a 'PROBE cyc' | sed 's/.*used_refs=\([0-9]*\).*/\1/' | sort -n | tail -1)"
g | grep -a -E "PROBE after_loop|LOOP_END|HOST_DONE" | sed 's/.*ATOL_DUMPHOST: //'
for m in Open GetParameters RequestKM ConfirmKM ProcessCheck Close; do echo "$m: ok=$(g | grep -a -c "CALL_END $m ok=1") ret0=$(g | grep -a -c "CALL_END $m ok=1 ret=0") ret1=$(g | grep -a -c "CALL_END $m ok=1 ret=1")"; done
echo "GetLastError values: $(g | grep -a 'CALL_END GetLastError' | sed 's/.*ret=\([0-9]*\).*/\1/' | sort | uniq -c | tr '\n' ' ')"
echo "crash lines: $(grep -a -c -E 'Fatal signal|F DEBUG|Abort message|overflow' $f) crash-buffer-fatal: $(grep -a -c -E 'Fatal signal' out/crash-$1.txt 2>/dev/null)"
grep -a "ATOL_FRAME_PROXY" $f | grep -a -E " $P " | grep -a -E "W |E |unloading|rescue|pushed" | sed 's/.*ATOL_FRAME_PROXY: //' | sed 's/[0-9]\+/N/g' | sort | uniq -c | sort -rn | head -8
tail -2 out/stdout-$1.txt 2>/dev/null
