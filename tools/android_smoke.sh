#!/usr/bin/env bash
# Installs each sample's debug APK on a running emulator or device and runs it for a fixed
# number of frames. On the way it sends the game to the background and brings it back. Then it
# checks in logcat that all of that happened and that the game shut down cleanly, and fetches
# a picture of the last frame.
#
#   (cd android && ./gradlew assembleDebug)
#   tools/android_smoke.sh [SCREENSHOT_DIR] [SAMPLE...]
set -euo pipefail

root="$(cd "$(dirname "$0")/.." && pwd)"
shots="${1:-}"
samples=("${@:2}")
[ ${#samples[@]} -gt 0 ] || samples=(platformer fps crpg rts)
# Emulators draw in software, so keep the run short.
frames="${SPLITTER_SMOKE_FRAMES:-120}"
patience="${SPLITTER_SMOKE_SECONDS:-240}"
failed=0
shot="$(mktemp)"
trap 'rm -f "$shot"' EXIT
[ -n "$shots" ] && mkdir -p "$shots"

# A freshly booted emulator may still show the lock screen, which pauses and
# closes a launched activity at once. Wake it, unlock it, and keep it awake.
adb wait-for-device
until [ "$(adb shell getprop sys.boot_completed | tr -d '\r')" = "1" ]; do sleep 2; done
adb shell input keyevent KEYCODE_WAKEUP
adb shell wm dismiss-keyguard
adb shell svc power stayon true
# On a slow emulator the system's own "isn't responding" dialogs, and the hint about leaving
# full screen, take the focus away from the game, which pauses it for good.
adb shell settings put global hide_error_dialogs 1
adb shell settings put secure immersive_mode_confirmations confirmed
sleep 2

# Waits until the game has logged a line with this text. False if it takes too long.
wait_for() {
    for _ in $(seq "$patience"); do
        if adb logcat -d -s splitter:I | grep -q "$1"; then return 0; fi
        sleep 1
    done
    return 1
}

for sample in "${samples[@]}"; do
    apk="$root/android/app/build/outputs/apk/$sample/debug/app-$sample-debug.apk"
    package="org.splitter.$sample"
    activity="$package/org.splitter.engine.SplitterActivity"
    adb install -r "$apk" > /dev/null
    adb logcat -c
    adb shell am start -W -n "$activity" \
        --es args "'--frames $frames --screenshot /data/data/$package/files/shot.png'" > /dev/null
    ok=1
    wait_for "started from" || ok=0
    sleep 5
    adb shell input keyevent KEYCODE_HOME
    wait_for "Paused after" || ok=0
    adb shell am start -n "$activity" > /dev/null # the same activity comes back
    wait_for "Resumed" || ok=0
    wait_for "Shut down after $frames frames" || ok=0
    # The game's own picture of its last frame, because screencap shows black on slow emulators.
    adb exec-out run-as "$package" cat files/shot.png > "$shot" || true
    if [ "$(wc -c < "$shot")" -lt 10000 ]; then # as small as an empty screen's
        echo "     $sample drew nothing"
        ok=0
    fi
    if [ -n "$shots" ]; then cp "$shot" "$shots/android-$sample.png"; fi
    if [ $ok = 1 ]; then
        echo "ok   $sample"
    else
        echo "FAIL $sample"
        adb logcat -d -s SDL:V SDL/APP:V splitter:V ActivityTaskManager:I AndroidRuntime:E DEBUG:V libc:V | tail -150 || true
        failed=1
    fi
    adb logcat -d -s splitter:W | grep -v "beginning of" | sed 's/^/     /' || true
    adb shell am force-stop "$package" || true
done
exit $failed
