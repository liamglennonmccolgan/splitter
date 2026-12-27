#!/usr/bin/env bash
# Runs each sample on an iPhone simulator for a fixed number of frames. On the way it sends the
# game to the background and brings it back. Then it checks in the game's log that all of that
# happened and that the game shut down cleanly, and keeps a picture of its last frame.
#
#   cmake --preset ios && cmake --build --preset ios-simulator
#   tools/ios_smoke.sh [SCREENSHOT_DIR] [SAMPLE...]
#
# SPLITTER_SMOKE_DEVICE names the simulator ("iPad Pro 13-inch (M5)"), rather than the newest iPhone.
# Bash 3.2, which macOS has, must be able to run this.
set -euo pipefail

root="$(cd "$(dirname "$0")/.." && pwd)"
shots="${1:-$root/build/ios-screenshots}"
samples=("${@:2}")
[ ${#samples[@]} -gt 0 ] || samples=(platformer fps crpg rts)
patience="${SPLITTER_SMOKE_SECONDS:-240}"
failed=0
mkdir -p "$shots"

device="$(xcrun simctl list devices available --json | python3 -c '
import json, os, re, sys
wanted = os.environ.get("SPLITTER_SMOKE_DEVICE", "")
found = []
for runtime, devices in json.load(sys.stdin)["devices"].items():
    version = re.search(r"\.iOS-(\d+)-(\d+)", runtime)
    for d in devices if version else []:
        if d["name"] == wanted or (not wanted and d["name"].startswith("iPhone")):
            found.append(([int(n) for n in version.groups()], d["name"], d["udid"]))
if not found:
    sys.exit("No simulator found: install one in Xcode > Settings > Components")
version, name, udid = max(found)
print(f"Running on {name}, iOS {version[0]}.{version[1]}", file=sys.stderr)
print(udid)')"
xcrun simctl bootstatus "$device" -b > /dev/null
# The app that sends the games to the background. Its first start on a new simulator takes a minute.
xcrun simctl launch "$device" com.apple.Preferences > /dev/null
sleep 5

# Waits until the game has logged a line with this text. False if it takes too long, or if the
# game is over without it.
wait_for() {
    local _
    for _ in $(seq "$patience"); do
        if grep -qF "$1" "$log"; then return 0; fi
        if ! kill -0 "$running" 2> /dev/null; then break; fi
        sleep 1
    done
    grep -qF "$1" "$log" && return 0
    echo "     $sample never logged \"$1\""
    return 1
}

# Starts the game, leaves it for Settings, comes back, and sees it through to its last frame.
play() {
    : > "$log"
    xcrun simctl launch --console-pty "$device" "$id" \
        --frames "$frames" --screenshot "$data/tmp/shot.png" > "$log" 2>&1 &
    running=$!
    ok=1
    wait_for "started from" || ok=0
    sleep 3
    # The whole screen, to see that the game fills it the right way up.
    xcrun simctl io "$device" screenshot "$shots/ios-$sample-screen.png" > /dev/null 2>&1 || true
    local switch=$SECONDS
    xcrun simctl launch "$device" com.apple.Preferences > /dev/null
    echo "     Settings opened over $sample in $((SECONDS - switch)) s"
    wait_for "Paused after" || ok=0
    sleep 2
    xcrun simctl launch "$device" "$id" > /dev/null # the same one comes back
    wait_for "Resumed" || ok=0
    wait_for "Shut down after $frames frames" || ok=0
}

for sample in "${samples[@]}"; do
    # Long enough to leave the game before it is over: a simulator takes many seconds to switch
    # apps, while the platformer runs on at 60 frames a second.
    case "$sample" in
        platformer) frames=3600 ;;
        crpg) frames=900 ;;
        *) frames=2400 ;;
    esac
    frames="${SPLITTER_SMOKE_FRAMES:-$frames}"
    app="$root/build/ios/apps/$sample/RelWithDebInfo-iphonesimulator/splitter_$sample.app"
    id="$(/usr/libexec/PlistBuddy -c 'Print CFBundleIdentifier' "$app/Info.plist")"
    log="$shots/ios-$sample.log"
    shot="$shots/ios-$sample.png"
    rm -f "$shot"
    xcrun simctl install "$device" "$app"
    data="$(xcrun simctl get_app_container "$device" "$id" data)"
    start=$SECONDS
    play
    if grep -qF "Shut down after" "$log" && ! grep -qF "Paused after" "$log"; then
        # On a busy machine, switching apps can take longer than the whole game.
        echo "     $sample was over before Settings opened; playing it again for longer"
        xcrun simctl terminate "$device" "$id" 2> /dev/null || true
        wait "$running" 2> /dev/null || true
        frames=$((frames * 3))
        play
    fi
    cp "$data/tmp/shot.png" "$shot" 2> /dev/null || true
    if [ ! -f "$shot" ] || [ "$(wc -c < "$shot")" -lt 10000 ]; then # as small as an empty screen's
        echo "     $sample drew nothing"
        ok=0
    fi
    if grep -E "\[splitter (warn |error)\]" "$log" > /dev/null; then
        echo "     $sample logged a warning or an error"
        ok=0
    fi
    if [ $ok = 1 ]; then
        echo "ok   $sample ($((SECONDS - start)) s)"
    else
        echo "FAIL $sample"
        failed=1
    fi
    sed 's/^/     /' "$log" | tail -60
    xcrun simctl terminate "$device" "$id" 2> /dev/null || true
    wait "$running" 2> /dev/null || true
done
exit $failed
