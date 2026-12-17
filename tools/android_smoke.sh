#!/usr/bin/env bash
# Installs each sample's debug APK on a running emulator or device, runs it
# for a fixed number of frames, and checks in logcat that it started and shut
# down cleanly. Saves a screenshot of each one while it runs.
#
#   (cd android && ./gradlew assembleDebug)
#   tools/android_smoke.sh [SCREENSHOT_DIR]
set -euo pipefail

root="$(cd "$(dirname "$0")/.." && pwd)"
shots="${1:-}"
frames=600
failed=0
[ -n "$shots" ] && mkdir -p "$shots"

for sample in platformer fps crpg rts; do
    apk="$root/android/app/build/outputs/apk/$sample/debug/app-$sample-debug.apk"
    package="org.splitter.$sample"
    adb install -r "$apk" > /dev/null
    adb logcat -c
    adb shell am start -W -n "$package/org.splitter.engine.SplitterActivity" \
        --es args "--frames $frames" > /dev/null
    sleep 6
    if [ -n "$shots" ]; then
        adb exec-out screencap -p > "$shots/android-$sample.png" || true
    fi
    # Wait up to a minute for the game to finish its frames.
    for _ in $(seq 60); do
        if adb logcat -d -s splitter:I | grep -q "Shut down after"; then break; fi
        sleep 1
    done
    log="$(adb logcat -d -s splitter:V)"
    if echo "$log" | grep -q "started from" && echo "$log" | grep -q "Shut down after $frames frames"; then
        echo "ok   $sample"
    else
        echo "FAIL $sample"
        echo "$log" | tail -20
        adb logcat -d | grep -E "AndroidRuntime|SDL|DEBUG" | tail -40 || true
        failed=1
    fi
    echo "$log" | grep -E "error|warn" | sed 's/^/     /' || true
    adb shell am force-stop "$package" || true
done
exit $failed
