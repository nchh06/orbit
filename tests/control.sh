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
server_config="$XDG_CONFIG_HOME/orbit/config.toml"
client_config_home="$work/client-config"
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
    XDG_CONFIG_HOME="$client_config_home" \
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
        printf 'Orbit stdout:\n' >&2
        cat "$work/stdout" >&2
        fail "expected stdout to contain exactly: $1"
    fi
}

expect_error() {
    local text
    for text in "$@"; do
        if grep -Fiq -- "$text" "$work/stderr"; then
            return
        fi
    done
    cat "$work/stderr" >&2
    fail "expected stderr to mention one of: $*"
}

expect_status() {
    expect_exit 0 status
    expect_output "$1"
}

replace_server_config() {
    # Write in the same directory so publishing the new file is one rename.
    printf '%s\n' "$@" >"$server_config.next"
    mv -- "$server_config.next" "$server_config"
}

expect_reload() {
    expect_exit 0 reload
    expect_output 'Orbit configuration reloaded.'
    expect_status expanded
}

expect_server_pid() {
    local reply
    reply=$(gdbus call --session --timeout 2 --dest org.freedesktop.DBus \
        --object-path /org/freedesktop/DBus \
        --method org.freedesktop.DBus.GetConnectionUnixProcessID "$control_name") ||
        fail 'could not query the Orbit control service PID'
    [[ $reply == "(uint32 $server,)" ]] ||
        fail "expected Orbit control service PID $server, got $reply"
}

expect_apply() {
    local expected=$1 file=${2:-$server_config} hash=${3:-} reply
    if [[ -z $hash ]]; then
        hash=$(sha256sum <"$server_config")
        hash=${hash%% *}
    fi
    reply=$(gdbus call --session --timeout 2 --dest "$control_name" \
        --object-path /io/github/nchh06/Orbit --method "$control_iface.ReloadSnapshot" "$file" "$hash") ||
        fail 'Settings reload did not return a status'
    [[ $reply == "('$expected',)" ]] || fail "expected Settings status $expected, got $reply"
}

if [[ ${1:-} == rust ]]; then
    # Only the server should read its launch config, and only on launch/reload.
    mkdir -p -- "${server_config%/*}" "$client_config_home/orbit"
    printf '%s\n' 'motion = [' >"$client_config_home/orbit/config.toml"
    expect_exit 1 reload
    expect_error 'Orbit is not running on this display'
fi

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

for verb in status toggle expand collapse quit reload; do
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

if [[ ${1:-} == rust ]]; then
    control_iface=io.github.nchh06.Orbit.Control1
    display_hash=$(printf '%s' "$display" | sha256sum)
    control_name="$control_iface.d${display_hash%% *}"
    expect_server_pid
    # Check that the existing command still takes one string and returns one boolean.
    reply=$(gdbus call --session --timeout 2 --dest "$control_name" \
        --object-path /io/github/nchh06/Orbit --method "$control_iface.Command" status) ||
        fail 'direct Orbit status command failed'
    [[ $reply == '(true,)' ]] || fail "expected a single true status boolean, got $reply"

    replace_server_config 'motion = ['
    guard=(gdbus call --session --timeout 2 --dest "$control_name"
        --object-path /io/github/nchh06/Orbit --method "$control_iface.ReloadIfCurrent")
    legacy_apply=(gdbus call --session --timeout 2 --dest "$control_name"
        --object-path /io/github/nchh06/Orbit --method "$control_iface.ReloadWithStatus")
    if reply=$("${guard[@]}" "$client_config_home/orbit/config.toml" 2>&1); then
        fail 'accepted a different Settings file'
    fi
    [[ $reply == *'different configuration file'* ]] || fail "unexpected guard error: $reply"
    reply=$("${legacy_apply[@]}" "$client_config_home/orbit/config.toml")
    [[ $reply == "('mismatch',)" ]] || fail "unexpected legacy path status: $reply"
    expect_apply mismatch "$client_config_home/orbit/config.toml"
    expect_apply unconfirmed
    expect_exit 1 reload
    expect_error 'invalid TOML'
    expect_status expanded

    # Both enabling and explicitly disabling the bar border must be reloadable.
    replace_server_config 'notch_border = true' 'background_color = "#334466"'
    saved_hash=$(sha256sum <"$server_config")
    saved_hash=${saved_hash%% *}
    expect_apply applied "$server_config" "$saved_hash"
    replace_server_config 'notch_border = true' 'background_color = "#334466"' '# New comment'
    expect_apply snapshot-mismatch "$server_config" "$saved_hash"
    reply=$("${legacy_apply[@]}" "$server_config")
    [[ $reply == "('applied',)" ]] || fail "unexpected legacy reload status: $reply"
    reply=$("${guard[@]}" "$server_config") || fail 'matching Settings file rejected'
    [[ $reply == '(true,)' ]] || fail "unexpected reload reply: $reply"
    # An unrelated launch flag is not an override, even if the bar is closed.
    expect_exit 0 collapse
    reply=$("${guard[@]}" "$server_config") || fail 'matching Settings file rejected'
    [[ $reply == '(false,)' ]] || fail "unexpected collapsed reload reply: $reply"
    expect_apply applied
    expect_status collapsed
    expect_exit 0 expand
    expect_reload
    replace_server_config 'notch_border = false' 'accent_color = "#77ddcc"'
    expect_reload
    expect_server_pid

    # Launch --motion dynamic must mask the file's motion setting.
    replace_server_config 'background_opacity = 80' 'volume_step = 9' 'motion = "off"'
    expect_apply overridden
    expect_reload

    replace_server_config 'reserve_space = true' 'offset_y = 12' 'expanded_clock = false' \
        'font_family = "Sans"' 'ui_scale = 115' 'shadow = true' 'corner_radius = 12' \
        'page_order = "home,time,shelf,calendar,quick,notifications"' 'battery = false'
    expect_reload
    expect_server_pid
    replace_server_config 'native_sound = false' 'banner_seconds = 6' 'app_dnd = true' \
        'fullscreen_alerts = false' 'game_allow = "timer"' 'fullscreen_allow = "battery"' \
        'quick_dnd = false' 'favorites = false' 'favorite_apps = "org.example.Test.desktop"'
    expect_apply applied
    expect_reload
    expect_server_pid
    # Changing subscriptions and removing their settings must not restart the bar.
    replace_server_config 'camera_alerts = false' 'wifi_alerts = false' 'headset_battery = false' \
        'hide_fullscreen = false' 'game_apps = "synthetic"' 'hide_exceptions = "example"' \
        'system_metrics = false' 'quick_wifi = false' 'quick_mic = false' 'clipboard_history = true' \
        'shelf_thumbnails = false' 'brightness_control = false' 'calendar_events = true' \
        'holiday_lunar = false' 'artwork = false' 'synced_lyrics = true' 'tab_sources = false'
    expect_apply applied
    replace_server_config 'quick_tools = false' 'calendar = false' 'media_volume = false'
    expect_apply applied
    expect_server_pid
    # A missing fixed output blocks the entire batch, but the file can be corrected.
    replace_server_config 'offset_y = 22' 'monitor_mode = "fixed"' 'monitor_connector = "Missing-99"'
    expect_apply blocked
    expect_exit 1 reload
    replace_server_config 'monitor_mode = "all"' 'touchpad_gestures = true' 'countdown_minutes = 9' \
        'focus_minutes = 32' 'break_minutes = 7' 'shelf_capacity = 6' 'webcam = true' \
        'webcam_quality = 1080' 'webcam_delay = 3' 'webcam_mirror = true' 'webcam_mic = true' \
        'hide_app_content = true' 'app_fallback = false' 'notification_center = false' \
        'allow_apps = "sample"' 'block_apps = "other"'
    expect_apply applied
    expect_server_pid
    replace_server_config 'background_opacity = 90' 'volume_step = 12' 'persist_shelf = true' \
        'motion = "off"'
    expect_apply restart
    expect_exit 1 reload
    expect_error persist_shelf
    expect_error restart
    expect_status expanded

    replace_server_config 'background_opacity = 10' 'motion = "off"'
    expect_apply unconfirmed
    expect_exit 1 reload
    expect_error background_opacity --background-opacity
    expect_status expanded

    replace_server_config 'background_opacity = 95' 'volume_step = 4'
    expect_reload
    for step in {6..13}; do
        replace_server_config "volume_step = $step"
        expect_reload
    done
    # Removing the file reverts to defaults, still subject to launch options.
    rm -- "$server_config"
    empty_hash=$(printf '' | sha256sum)
    expect_apply snapshot-mismatch "$server_config" "${empty_hash%% *}"
    expect_reload
    expect_server_pid
else
    expect_exit 1 reload
    expect_error 'Reload requires the Rust build.'
    expect_status expanded
fi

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
