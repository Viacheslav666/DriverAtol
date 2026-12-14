#!/bin/bash
# usage: go.sh <tag> <lib> <script> [force_rescue 0/1]   (host side)
# Retries ONLY when the VM died before the add-in was loaded (TCG/ART start-up flake of the arm64 emulator,
# no "JNI_OnLoad: proxy"/"loaded original" line) - any crash after the driver is loaded counts as a real failure.
export PATH=/home/box/android-sdk/platform-tools:$PATH
A="adb -s emulator-5560"; D=/data/local/tmp/v5; cd /workspace/atol-final-v5/test
T=$1; mkdir -p out
$A shell "setprop debug.atol.proxy.rescue ${4:-0}; setprop dalvik.vm.usejit false; ip route | grep -q default || ip route add default via 192.168.200.1 dev radio0"
$A push $2 $D/lib-$T.so >/dev/null; $A push $3 $D/ >/dev/null
for att in 1 2 3 4 5 6; do
  $A shell "rm -f /data/local/tmp/repro/ctx/ext-files/drivers10/logs/*"
  $A shell "sh $D/run.sh $T $D/lib-$T.so $D/$(basename $3)"
  for f in logcat stdout crash art; do $A pull $D/$f-$T.txt out/ >/dev/null 2>&1; done
  if grep -q "loaded original" out/logcat-$T.txt; then break; fi
  echo "attempt $att: VM died before the add-in was loaded (emulator start-up flake) -> retry"
  cp out/crash-$T.txt out/startflake-$T-$att.txt
done
$A shell "setprop debug.atol.proxy.rescue 0"
echo "== $T attempts=$att"; grep -c "PROBE cyc" out/logcat-$T.txt; grep -E "HOST_DONE|LOOP_END" out/logcat-$T.txt; tail -2 out/stdout-$T.txt
