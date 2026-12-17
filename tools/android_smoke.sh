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
# Emulators render Vulkan in software (SwiftShader), so keep the run short.
frames=120
failed=0
[ -n "$shots" ] && mkdir -p "$shots"

# A freshly booted emulator may still show the lock screen, which pauses and
# closes a launched activity at once. Wake it, unlock it, and keep it awake.
adb wait-for-device
until [ "$(adb shell getprop sys.boot_completed | tr -d '\r')" = "1" ]; do sleep 2; done
adb shell input keyevent KEYCODE_WAKEUP
adb shell wm dismiss-keyguard
adb shell svc power stayon true
sleep 2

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
    # Wait up to three minutes for the game to finish its frames.
    for _ in $(seq 180); do
        if adb logcat -d -s splitter:I | grep -q "Shut down after"; then break; fi
        sleep 1
    done
    log="$(adb logcat -d -s splitter:V)"
    if echo "$log" | grep -q "started from" && echo "$log" | grep -q "Shut down after $frames frames"; then
        echo "ok   $sample"
    else
        echo "FAIL $sample"
        echo "$log" | tail -20
        adb logcat -d -s SDL:V SDL/APP:V splitter:V ActivityTaskManager:I AndroidRuntime:E DEBUG:V libc:V | tail -150 || true
        failed=1
    fi
    echo "$log" | grep -E "error|warn" | sed 's/^/     /' || true
    adb shell am force-stop "$package" || true
done
exit $failed
