#!/usr/bin/env bash
set -euo pipefail
if [[ $# != 2 ]]; then
    echo "Usage: bash tests/compare-cli.sh BEFORE_EXECUTABLE AFTER_EXECUTABLE" >&2
    exit 2
fi
for binary in "$@"; do
    if [[ ! -f $binary || ! -x $binary ]]; then
        printf 'Not an executable file: %s\n' "$binary" >&2
        exit 2
    fi
done
before=$(realpath -- "$1")
after=$(realpath -- "$2")
ulimit -c 0

exec env -i PATH=/usr/bin HOME=/tmp/home LC_ALL=C.UTF-8 \
    timeout --kill-after=2s 30s bwrap --die-with-parent --new-session \
    --unshare-net --unshare-pid --unshare-ipc --unshare-uts \
    --ro-bind /usr /usr --symlink usr/lib /lib --symlink usr/lib /lib64 --symlink usr/bin /bin \
    --proc /proc --dev /dev --tmpfs /tmp --dir /tmp/home --chdir /tmp \
    --ro-bind "$before" /before/orbit --ro-bind "$after" /after/orbit \
    -- /usr/bin/bash -eu -c '
    compare() {
        local name=$1 expected=$2 before=0 after=0 stream failed=0
        shift 2
        /before/orbit "$@" >before.stdout 2>before.stderr || before=$?
        /after/orbit "$@" >after.stdout 2>after.stderr || after=$?
        # Only the Rust entry point loads TOML. Compare all shared options.
        if [[ $name == help ]]; then
            grep -qx "Open Orbit Settings: orbit settings" after.stdout
            sed -i "/^  --check-config /d; /^Open Orbit Settings: orbit settings$/d" after.stdout
        fi
        if [[ $before != "$after" || $before != "$expected" ]]; then
            printf "%s: expected exit %s, got before=%s after=%s\n" \
                "$name" "$expected" "$before" "$after" >&2
            failed=1
        fi
        for stream in stdout stderr; do
            if ! cmp -s -- "before.$stream" "after.$stream"; then
                printf "%s: %s differs\n" "$name" "$stream" >&2
                failed=1
            fi
        done
        [[ $failed == 0 ]] || return 1
        printf "ok: %s (exit %s; shared output matches)\n" "$name" "$before"
    }

    compare help 0 --help
    compare unknown-option 2 --orbit-unknown-option
    compare missing-option-value 2 --offset-y
    compare invalid-integer 2 --offset-y "two words"
    compare positional 2 -- unexpected
    compare incompatible-options 2 --allow-noctalia-handoff --app-notifications --notification-backend mirror
    compare non-utf8-value 2 --monitor-mode fixed --monitor-connector "DP-$(printf "\\377")"
' </dev/null
