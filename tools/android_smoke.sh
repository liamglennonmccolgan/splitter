#!/usr/bin/env bash
# Installs each sample's debug APK on a running emulator or device and runs it for a fixed
# number of frames. On the way it sends the game to the background, brings it back, and changes the
# system's theme. Then it checks in logcat that all of that happened and that the game shut down
# cleanly, and fetches a picture of the last frame.
#
#   (cd android && ./gradlew assembleDebug)
#   tools/android_smoke.sh [SCREENSHOT_DIR] [SAMPLE...]
set -euo pipefail

root="$(cd "$(dirname "$0")/.." && pwd)"
shots="${1:-}"
samples=("${@:2}")
[ ${#samples[@]} -gt 0 ] || samples=(platformer fps crpg rts)
# Long enough to leave the game before it is over, and short enough for an emulator, which draws
# in software: the platformer at 60 frames a second, the village at one in three seconds.
declare -A lengths=([platformer]=1800 [fps]=120 [crpg]=20 [rts]=120)
patience="${SPLITTER_SMOKE_SECONDS:-240}"
overlay=com.android.theme.font.notoserifsource # off by default, and nothing the games show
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

# Android closed the game to start it anew, which SDL answers by ending the process.
recreated() {
    [[ "$(adb logcat -d -s SDL:V)" == *"activity finished"* ]]
}

# Waits until the game has logged a line with this text. False if it takes too long, or if the
# game is over without it.
wait_for() {
    local log
    for _ in $(seq "$patience"); do
        log="$(adb logcat -d -s splitter:I)"
        if [[ "$log" == *"$1"* ]]; then return 0; fi
        if [[ "$log" == *"Shut down after"* ]] || recreated; then break; fi
        sleep 1
    done
    echo "     $sample never logged \"$1\""
    return 1
}

launch() {
    adb logcat -c
    adb shell am start -W -n "$activity" \
        --es args "'--frames $frames --screenshot /data/data/$package/files/shot.png'" > /dev/null
}

for sample in "${samples[@]}"; do
    frames="${SPLITTER_SMOKE_FRAMES:-${lengths[$sample]}}"
    apk="$root/android/app/build/outputs/apk/$sample/debug/app-$sample-debug.apk"
    package="org.splitter.$sample"
    activity="$package/org.splitter.engine.SplitterActivity"
    adb install -r "$apk" > /dev/null
    launch
    ok=1
    if ! wait_for "started from"; then
        # A system that has only just booted is still changing its settings, and some changes make
        # Android recreate an activity in its first moments. Say why, and start the game once more.
        if recreated; then
            echo "     Android recreated $sample as it started; starting it again"
            adb logcat -d -b events | grep -i relaunch | sed 's/^/     /' || true
            launch
            wait_for "started from" || ok=0
        else
            ok=0
        fi
    fi
    sleep 3
    adb shell input keyevent KEYCODE_HOME
    wait_for "Paused after" || ok=0
    adb shell am start -n "$activity" > /dev/null # the same activity comes back
    wait_for "Resumed" || ok=0
    # A phone that changes its theme sends every app new resources. Android may do so by itself in
    # its first minutes, too. The game must play on rather than be closed and started anew.
    adb shell cmd overlay enable "$overlay" || echo "     This Android has no $overlay, so its theme stays as it is"
    adb shell cmd overlay disable "$overlay" || true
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
        adb logcat -d -b events | grep -i relaunch | sed 's/^/     /' || true
        adb logcat -d -s SDL:V SDL/APP:V splitter:V ActivityTaskManager:I AndroidRuntime:E DEBUG:V libc:V | tail -150 || true
        failed=1
    fi
    adb logcat -d -s splitter:W | grep -v "beginning of" | sed 's/^/     /' || true
    adb shell am force-stop "$package" || true
done
exit $failed
