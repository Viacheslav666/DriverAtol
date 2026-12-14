#!/system/bin/sh
# usage: run.sh <tag> <addin path> <script>   (device side, /data/local/tmp/v5)
cd /data/local/tmp/v5; T=$1
logcat -c; logcat -b crash -c
logcat -v threadtime -s ATOL_DUMPHOST:* ATOL_IRT:* ATOL_FRAME_PROXY:* DEBUG:* AndroidRuntime:* libc:* > logcat-$T.txt &
LP=$!
export HOST_SCRIPT=$3
CLASSPATH=/data/local/tmp/v5/repro.jar timeout 9000 /system/bin/app_process64 -Xint -Xnoimage-dex2oat -Xcheck:jni -Djava.library.path=/data/local/tmp/v5 /data/local/tmp/v5 ru.atol.repro.Fake1cCli $2 1 0 /data/local/tmp/v5/audit-$T.txt > stdout-$T.txt 2>&1 &
P=$!
( while kill -0 $P 2>/dev/null; do
    if grep -q HOST_DONE logcat-$T.txt; then sleep 4; kill -0 $P 2>/dev/null && kill -9 $P; break; fi
    sleep 3; done ) &
wait $P; echo "EXIT=$?" >> stdout-$T.txt
sleep 1; kill $LP
logcat -d -v threadtime | grep -E "art  |F DEBUG|JNI|ATOL_FRAME_PROXY" | tail -300 > art-$T.txt
logcat -b crash -d > crash-$T.txt
