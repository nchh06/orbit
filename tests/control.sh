#!/usr/bin/env bash
set -euo pipefail

fail() {
    printf 'control: %s\n' "$*" >&2
    exit 1
}

if (( $# > 1 )) || [[ $# == 1 && $1 != rust ]]; then
    echo "Usage inside the sandbox: bash /tests/control.sh [rust]" >&2
    exit 2
fi

# Check the sandbox before invoking Orbit, even for commands expected to fail.
[[ $(</proc/1/comm) == bwrap && ${HOME:-} == /tmp/home &&
    ${XDG_RUNTIME_DIR:-} == /tmp/r && ${WAYLAND_DISPLAY:-} == orbit-test &&
    ${ISLAND_TEST_DISPLAY:-} == orbit-test && ${GDK_BACKEND:-} == wayland &&
    ! -v DISPLAY && ! -v WAYLAND_SOCKET &&
    ${DBUS_SYSTEM_BUS_ADDRESS:-} == unix:path=/tmp/r/no-system-bus ]] ||
    fail 'run with bash tests/isolated-wayland.sh control [rust]'
awk -F ' - ' '
    {
        split($1, mount, " ")
        split($2, fs, " ")
        if (mount[5] == "/tmp") tmp = fs[1]
        if (mount[5] == "/run") run = fs[1]
        if (mount[5] ~ /^\/(tmp|run)\//) nested = 1
    }
    END { exit !(tmp == "tmpfs" && run == "tmpfs" && !nested) }
' /proc/self/mountinfo || fail 'requires private /tmp and /run mounts'
for dir in "$HOME" "$XDG_RUNTIME_DIR"; do
    [[ -d $dir && $(realpath -e -- "$dir") == "$dir" ]] ||
        fail "requires a private directory at $dir"
done
display="$XDG_RUNTIME_DIR/$WAYLAND_DISPLAY"
[[ -S $display && ! -L $display && ! -e /tmp/r/no-system-bus &&
    ! -L /tmp/r/no-system-bus ]] || fail 'requires private Wayland and no system bus'
[[ ${DBUS_SESSION_BUS_ADDRESS:-} =~ ^unix:path=(/tmp/[[:alnum:]_./-]+)(,guid=[[:xdigit:]]{32})?$ ]] ||
    fail 'requires an explicit private session bus socket under /tmp'
bus=${BASH_REMATCH[1]}
[[ -S $bus && $(realpath -e -- "$bus") == "$bus" ]] ||
    fail 'requires a session bus socket inside the sandbox'
[[ -x /build/orbit ]] || fail 'requires /build/orbit'

umask 077
work=$(mktemp -d /tmp/orbit-control.XXXXXXXX)
export XDG_CONFIG_HOME="$work/config"
server=
cleanup() {
    local rc=$?
    if [[ -n $server ]]; then
        kill -KILL "$server" 2>/dev/null || :
        wait "$server" 2>/dev/null || :
    fi
    if (( rc != 0 )) && [[ -f $work/server.log ]]; then
        cat "$work/server.log" >&2
    fi
}
trap cleanup EXIT

client() {
    timeout --kill-after=1s 3s /build/orbit "$@" >"$work/stdout" 2>"$work/stderr"
}

expect_exit() {
    local expected=$1 rc=0
    shift
    client "$@" || rc=$?
    if (( rc != expected )); then
        cat "$work/stderr" >&2
        fail "$*: expected exit $expected, got $rc"
    fi
}

expect_output() {
    if ! cmp -s "$work/stdout" <(printf '%s\n' "$1"); then
        printf 'Orbit status output:\n' >&2
        cat "$work/stdout" >&2
        fail "expected status to print $1"
    fi
}

expect_status() {
    expect_exit 0 status
    expect_output "$1"
}

expect_exit 1 status
/build/orbit --demo-media --motion dynamic --no-auto-open >"$work/server.log" 2>&1 &
server=$!
for ((i = 0; ; i++)); do
    kill -0 "$server" 2>/dev/null || fail 'Orbit exited before it was ready'
    if client status; then
        expect_output collapsed
        break
    else
        rc=$?
        if (( rc != 1 || i >= 99 )); then
            cat "$work/stderr" >&2
            fail "Orbit did not become ready (status exit $rc)"
        fi
    fi
    sleep .05
done

if [[ ${1:-} == rust ]]; then
    # Control commands must not parse the launch config again.
    mkdir -p -- "$XDG_CONFIG_HOME/orbit"
    printf '%s\n' 'motion = [' >"$XDG_CONFIG_HOME/orbit/config.toml"
    expect_status collapsed
fi

for verb in status toggle expand collapse quit; do
    expect_exit 2 "$verb" unexpected
done
WAYLAND_DISPLAY=orbit-test-missing expect_exit 1 status
WAYLAND_DISPLAY=orbit-test-missing expect_exit 1 quit
WAYLAND_DISPLAY="$display" expect_status collapsed

# Check the logical target immediately, without waiting for Dynamic animation.
expect_exit 0 expand
expect_status expanded
expect_exit 0 expand
expect_status expanded
expect_exit 0 collapse
expect_status collapsed
expect_exit 0 collapse
expect_status collapsed
for ((i = 0; i < 8; i++)); do
    expect_exit 0 toggle
    expect_status expanded
    expect_exit 0 toggle
    expect_status collapsed
done
for verb in expand collapse toggle toggle toggle; do
    expect_exit 0 "$verb"
done
expect_status expanded

expect_exit 0 quit
for ((i = 0; i < 100; i++)); do
    kill -0 "$server" 2>/dev/null || break
    sleep .05
done
if kill -0 "$server" 2>/dev/null; then
    fail 'Orbit did not exit after quit'
fi
rc=0
wait "$server" || rc=$?
server=
(( rc == 0 )) || fail "Orbit exited with status $rc after quit"
expect_exit 1 status
echo 'ok: isolated Orbit controls'
