#!/usr/bin/env bash
set -euo pipefail
if [[ $# != 1 ]]; then
    echo "Usage: bash tests/config.sh RUST_EXECUTABLE" >&2
    exit 2
fi
if [[ ! -f $1 || ! -x $1 ]]; then
    printf 'Not an executable file: %s\n' "$1" >&2
    exit 2
fi
if [[ ! -x /usr/bin/bwrap ]]; then
    echo 'Required tool not found at /usr/bin/bwrap' >&2
    exit 1
fi
binary=$(realpath -- "$1")
ulimit -c 0

exec env -i PATH=/usr/bin HOME=/tmp/home XDG_CONFIG_HOME=/tmp/xdg-config LC_ALL=C.UTF-8 \
    timeout --kill-after=2s 30s bwrap --die-with-parent --new-session \
    --unshare-net --unshare-pid --unshare-ipc --unshare-uts \
    --ro-bind /usr /usr --symlink usr/lib /lib --symlink usr/lib /lib64 --symlink usr/bin /bin \
    --proc /proc --dev /dev --tmpfs /tmp --dir /tmp/home --chdir /tmp \
    --ro-bind "$binary" /orbit/orbit \
    -- /usr/bin/bash -eu -c '
    expect_exit() {
        local name=$1 expected=$2 status=0
        shift 2
        "$@" >orbit.stdout 2>orbit.stderr || status=$?
        if [[ $status != "$expected" ]]; then
            printf "%s: expected exit %s, got %s\n" "$name" "$expected" "$status" >&2
            cat orbit.stderr >&2
            return 1
        fi
        printf "ok: %s (exit %s)\n" "$name" "$status"
    }

    check() {
        local name=$1 expected=$2
        shift 2
        expect_exit "$name" "$expected" /orbit/orbit --check-config "$@"
    }

    xdg_config=$XDG_CONFIG_HOME/orbit/config.toml
    home_config=$HOME/.config/orbit/config.toml
    mkdir -p -- "${xdg_config%/*}" "${home_config%/*}"

    check missing-config 0
    expect_exit settings-extra-argument 2 /orbit/orbit settings --smoke
    grep -qx "Usage: orbit settings" orbit.stderr
    : > "$xdg_config"
    check empty-config 0

    cat > valid.toml <<EOF
motion = "dynamic"
reserve_space = true
offset_y = 0
media_alerts = false
app_notifications = true
notification_backend = "native"
allow_noctalia_handoff = true
EOF
    cp -- valid.toml "$xdg_config"
    printf "%s\n" "motion = [" > "$home_config"
    check xdg-config-takes-priority 0
    expect_exit invalid-home-config 2 env -u XDG_CONFIG_HOME /orbit/orbit --check-config
    mkdir -p -- relative-config/orbit
    cp -- valid.toml relative-config/orbit/config.toml
    expect_exit relative-xdg-uses-invalid-home 2 env XDG_CONFIG_HOME=relative-config /orbit/orbit --check-config

    cp -- valid.toml "$home_config"
    printf "%s\n" "motion = [" > "$xdg_config"
    expect_exit valid-home-config 0 env -u XDG_CONFIG_HOME /orbit/orbit --check-config
    printf "%s\n" "motion = [" > relative-config/orbit/config.toml
    expect_exit relative-xdg-uses-valid-home 0 env XDG_CONFIG_HOME=relative-config /orbit/orbit --check-config
    check invalid-toml 2
    expect_exit help-with-broken-config 0 /orbit/orbit --help
    if ! grep -Fq -- "--check-config" orbit.stdout; then
        echo "Expected --help to list --check-config" >&2
        exit 1
    fi

    config_case() {
        local name=$1 expected=$2 content=$3
        shift 3
        printf "%s\n" "$content" > "$xdg_config"
        check "$name" "$expected" "$@"
    }

    config_case unknown-key 2 "unknown_key = true"
    config_case wrong-boolean-type 2 "reserve_space = \"true\""
    config_case wrong-integer-type 2 "offset_y = 1.5"
    config_case negative-offset 2 "offset_y = -1"
    config_case offset-too-large 2 "reserve_space = true
offset_y = 2147483647"
    config_case handoff-without-notifications 2 "app_notifications = false
notification_backend = \"native\"
allow_noctalia_handoff = true"
    config_case handoff-with-mirror-backend 2 "app_notifications = true
notification_backend = \"mirror\"
allow_noctalia_handoff = true"
    config_case invalid-motion 2 "motion = \"wrong\""
    config_case legacy-page-order 0 "page_order = \"quick,calendar,shelf,home,notifications\""
    config_case time-page 0 "default_page = \"time\"
page_order = \"home,time,shelf,calendar,notifications,quick\""
    config_case incomplete-page-order 2 "page_order = \"home,time,shelf,calendar,quick\""
    config_case duplicate-time-page 2 "page_order = \"home,time,shelf,calendar,quick,time\""
    config_case cli-motion-wins 0 "motion = \"wrong\"" --motion smooth
    config_case compact-style-minimal 0 "compact_performance_style = \"minimal\""
    config_case compact-style-gauges 0 "compact_performance_style = \"gauges\""
    config_case compact-style-invalid 2 "compact_performance_style = \"graph\""
    grep -q -- "--compact-performance-style must be gauges or minimal" orbit.stderr
    config_case compact-style-cli-wins 0 "compact_performance_style = \"graph\"" --compact-performance-style gauges
    config_case compact-style-cli-invalid 2 "compact_performance_style = \"gauges\"" --compact-performance-style=Minimal
    config_case compact-style-wrong-type 2 "compact_performance_style = false"
    config_case compact-metrics-reordered 0 "compact_performance_metrics = \"gpu,cpu-temp,ram\""
    config_case compact-metrics-empty 0 "compact_performance_metrics = \"\""
    config_case compact-metrics-duplicate 2 "compact_performance_metrics = \"cpu,cpu\""
    grep -q -- "--compact-performance-metrics expects unique" orbit.stderr
    config_case compact-metrics-unknown 2 "compact_performance_metrics = \"cpu,vram\""
    config_case compact-metrics-trailing-separator 2 "compact_performance_metrics = \"gpu,\""
    config_case compact-metrics-wrong-type 2 "compact_performance_metrics = [\"cpu\"]"
    config_case compact-metrics-cli-empty-wins 0 "compact_performance_metrics = \"cpu,cpu\"" --compact-performance-metrics=
    config_case compact-metrics-cli-override 0 "compact_performance_metrics = \"cpu,cpu\"" --compact-performance-metrics gpu,cpu
    for metric in cpu ram cpu_temp gpu; do
        key="compact_performance_${metric}_color"
        flag="--${key//_/-}"
        config_case "$key-black" 0 "$key = \"#000000\""
        config_case "$key-bare" 0 "$key = \"aB129F\""
        config_case "$key-reset" 0 "$key = \"\""
        config_case "$key-invalid" 2 "$key = \"#1234\""
        grep -q -- "$flag expects RRGGBB or #RRGGBB" orbit.stderr
        config_case "$key-cli-wins" 0 "$key = \"#1234\"" "$flag" 123456
        config_case "$key-cli-invalid" 2 "$key = \"#123456\"" "$flag=#12345678"
        config_case "$key-wrong-type" 2 "$key = 123456"
    done
    config_case cli-inline-wins 0 "offset_y = -1" --offset-y=0
    config_case config-is-not-a-command 0 "game_apps = \"--allow-noctalia-handoff\""
    config_case explicit-consent-required 2 "allow_noctalia_handoff = \"true\""
    config_case no-implicit-boolean 2 "webcam = 1"
    config_case duplicate-key 2 "media_alerts = true
media_alerts = false"
    config_case missing-notification-backend 2 "app_notifications = true"
    config_case cli-disables-notifications 0 "app_notifications = true" --no-app-notifications
    config_case disabled-notifications-need-no-backend 0 "app_notifications = false"
    config_case cli-enabling-notifications-needs-backend 2 "app_notifications = false" --app-notifications

    # An invalid byte in a comment still makes the file invalid UTF-8.
    printf "# \377\n" > "$xdg_config"
    check invalid-utf8 2

    # A valid TOML comment isolates the size limit from syntax errors.
    printf "#%65534s\n" "" > "$xdg_config"
    check config-at-64-kib 0
    printf "\n" >> "$xdg_config"
    check config-over-64-kib 2

    cp -- valid.toml "$xdg_config"
    check positional-after-double-dash 2 -- unexpected
    check check-with-auto-restart 0 --auto-restart
    if ! cmp -s orbit.stdout <(printf "%s\n" "Orbit configuration is valid."); then
        echo "Expected --check-config --auto-restart to report a valid configuration" >&2
        exit 1
    fi

    # A blocking open would hang on this FIFO because it has no writer.
    fifo_config_home=/tmp/fifo-config
    mkdir -p -- "$fifo_config_home/orbit"
    mkfifo -- "$fifo_config_home/orbit/config.toml"
    expect_exit fifo-config 2 timeout --kill-after=1s 5s \
        env XDG_CONFIG_HOME="$fifo_config_home" /orbit/orbit --check-config
' </dev/null
