#!/usr/bin/env bash
# From the repository root, run after building build/test-audio.
set -euo pipefail

if [[ ! -x build/test-audio ]]; then
    echo "Run make build/test-audio, then bash tests/audio-isolated.sh from the repository root." >&2
    exit 1
fi

# Mount only the test binary and system files. Device nodes and runtime
# sockets from the host (including the host session bus) are not mounted.
exec bwrap \
    --unshare-net --unshare-pid --unshare-ipc --unshare-uts --die-with-parent \
    --dev /dev --proc /proc --tmpfs /tmp --tmpfs /run \
    --ro-bind /usr /usr --symlink usr/lib /lib --symlink usr/lib /lib64 \
    --symlink usr/bin /bin --ro-bind /etc /etc \
    --dir /fixture --ro-bind "$PWD/build/test-audio" /fixture/test-audio \
    --chdir /fixture \
    -- /usr/bin/env -i HOME=/tmp/home XDG_RUNTIME_DIR=/tmp/r LC_ALL=C PATH=/usr/bin \
    bash -ec '
        umask 077
        mkdir -m 700 "$XDG_RUNTIME_DIR" "$HOME"
        exec dbus-run-session -- bash -s
    ' <<'SANDBOX'
set -euo pipefail
# Use local files without activating GVFS on the private session bus.
export GIO_USE_VFS=local

pids=()
cleanup() {
    local status=$?
    trap - EXIT
    if ((${#pids[@]})); then
        kill "${pids[@]}" 2>/dev/null || true
        wait "${pids[@]}" 2>/dev/null || true
    fi
    if ((status)); then
        for log in /tmp/pipewire.log /tmp/pipewire-pulse.log /tmp/wireplumber.log; do
            if [[ -f $log ]]; then
                printf '\n--- %s ---\n' "$log" >&2
                cat "$log" >&2
            fi
        done
    fi
    exit "$status"
}
trap cleanup EXIT
trap 'exit 130' INT
trap 'exit 143' TERM

pipewire >/tmp/pipewire.log 2>&1 &
pids+=("$!")
wireplumber >/tmp/wireplumber.log 2>&1 &
pids+=("$!")
pipewire-pulse >/tmp/pipewire-pulse.log 2>&1 &
pids+=("$!")

export PULSE_SERVER="unix:$XDG_RUNTIME_DIR/pulse/native"
export ISLAND_TEST_PULSE_SERVER="$PULSE_SERVER"
if ! timeout 10 bash -c 'until [[ -S ${PULSE_SERVER#unix:} ]] && pactl info >/dev/null 2>&1; do sleep 0.1; done'; then
    echo "Private PipeWire Pulse server did not become ready." >&2
    exit 1
fi
chmod 700 "$XDG_RUNTIME_DIR/pulse"

timeout 5 pactl load-module module-null-sink sink_name=Fixture >/dev/null
timeout 5 pactl load-module module-remap-source master=Fixture.monitor source_name=FakeMic >/dev/null
timeout 5 pactl set-default-sink Fixture
timeout 5 pactl set-default-source FakeMic

# Exercise attachment to the silent sink monitor without injecting audio.
timeout 60 /fixture/test-audio
SANDBOX
