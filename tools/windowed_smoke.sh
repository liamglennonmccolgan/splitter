#!/usr/bin/env bash
# Runs apps in real windows for CI, from the folder of a `ci` build:
#   tools/windowed_smoke.sh APP [ARGS...] [-- APP [ARGS...]]...
# APP is a folder in build/ci/apps. Prints how long each one took, and stops one
# that hangs. Fails if any failed, after running them all.
failed=0

run() {
    local app=build/ci/apps/$1/splitter_$1
    shift
    local start=$SECONDS
    local status=0
    echo "$app $*"
    case "$RUNNER_OS" in
        # Linux runners have no display, so they use a virtual X server.
        Linux) xvfb-run -a "$app" "$@" || status=$? ;;
        # macOS has no timeout command.
        macOS) perl -e 'alarm shift; exec @ARGV or die' 240 "$app" "$@" || status=$? ;;
        *) "$app" "$@" || status=$? ;;
    esac
    echo "== $app $*: exit $status after $((SECONDS - start)) s"
    if [ "$status" -ne 0 ]; then
        failed=1
    fi
}

command=()
for word in "$@" --; do
    if [ "$word" = "--" ]; then
        run "${command[@]}"
        command=()
    else
        command+=("$word")
    fi
done
exit $failed
