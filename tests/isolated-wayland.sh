#!/usr/bin/env bash
# Use virtual KWin without input, capture or display-control devices.
set -euo pipefail
case ${1:-} in
    ui|native|regression|handoff|control|smart-display) ;;
    settings)
        [[ $# == 2 && $2 == rust ]] ||
            { echo "Usage: bash tests/isolated-wayland.sh settings rust" >&2; exit 2; }
        ;;
    *)
        echo "Usage: bash tests/isolated-wayland.sh ui|native|regression|handoff|control|smart-display [rust]" >&2
        echo "       bash tests/isolated-wayland.sh settings rust" >&2
        exit 2
        ;;
esac
app_dir="$PWD/build"
if (( $# > 1 )); then
    if [[ $# != 2 || $2 != rust || $1 == ui || $1 == smart-display ]]; then
        echo "Only settings, regression, native, handoff and control accept the optional rust argument" >&2
        exit 2
    fi
    app_dir="$PWD/build/rust"
    [[ -x $app_dir/orbit ]] || { echo "Run make rust first" >&2; exit 1; }
fi
if [[ $1 == smart-display && ! -x $PWD/build/test-smart-display ]]; then
    echo "Run make build/test-smart-display first" >&2
    exit 1
fi
ulimit -c 0
graphics_env=()
deadline=(600s)
if [[ $1 == settings ]]; then
    # Virtual output needs a buffer allocator, not access to a real GPU.
    [[ -c /dev/udmabuf && -r /dev/udmabuf && -w /dev/udmabuf ]] ||
        { echo "Settings requires usable /dev/udmabuf for software EGL" >&2; exit 1; }
    graphics_env=(KWIN_COMPOSE=O2 KWIN_RENDER_NODES= LIBGL_ALWAYS_SOFTWARE=1 EGL_PLATFORM=surfaceless)
    graphics_mounts=(--dev-bind /dev/udmabuf /dev/udmabuf --tmpfs /sys)
    graphics_mounts+=(--ro-bind "$PWD/src/settings_theme.c" /src/settings_theme.c
                      --ro-bind "$PWD/src/settings_hybrid.h" /src/settings_hybrid.h
                      --ro-bind "$PWD/src/settings_scenes.h" /src/settings_scenes.h
                      --ro-bind "$PWD/src/orbit_settings_style.h" /src/orbit_settings_style.h
                      --ro-bind "$PWD/src/settings_font.c" /src/settings_font.c
                      --ro-bind "$PWD/src/settings_font.h" /src/settings_font.h
                      --ro-bind "$PWD/src/settings_theme.h" /src/settings_theme.h)
    deadline=(--kill-after=5s 75s)
else
    render=
    for node in /dev/dri/renderD*; do
        [[ -c $node && -r $node && -w $node ]] || continue
        render=${render:-$node}
        boot=/sys/class/drm/${node##*/}/device/boot_vga
        if [[ -r $boot && $(<"$boot") == 1 ]]; then render=$node; break; fi
    done
    [[ -n $render ]] || { echo "KWin requires a usable DRM render node" >&2; exit 1; }
    graphics_mounts=(--dev-bind "$render" "$render" --ro-bind /sys /sys)
fi
noctalia_masks=()
for cli in noctalia noctalia-shell; do
    if [[ $1 == handoff && $cli == noctalia ]]; then continue; fi
    # /usr is shared read-only; mask the executable and its /usr/bin alias.
    if noctalia_path=$(readlink -f -- "/usr/bin/$cli") &&
        [[ $noctalia_path == /usr/* && -f $noctalia_path ]]; then
        noctalia_masks+=(--ro-bind /dev/null "$noctalia_path")
    fi
done
exec env -i PATH=/usr/bin HOME=/tmp/home LC_ALL=C.UTF-8 XDG_RUNTIME_DIR=/tmp/r \
    ISLAND_TEST_SOAK=1 ORBIT_SOAK_ROUNDS="${ORBIT_SOAK_ROUNDS:-30}" \
    GSK_RENDERER=cairo GIO_USE_VFS=local GDK_DEBUG=no-portals GTK_A11Y=none GDK_BACKEND=wayland \
    "${graphics_env[@]}" \
    timeout "${deadline[@]}" bwrap --die-with-parent --unshare-net --unshare-pid --unshare-ipc --unshare-uts \
    --ro-bind /usr /usr --symlink usr/lib /lib --symlink usr/lib /lib64 --symlink usr/bin /bin \
    --ro-bind /etc/fonts /etc/fonts --ro-bind /etc/xdg /etc/xdg --ro-bind /etc/passwd /etc/passwd \
    --ro-bind /etc/group /etc/group --ro-bind /etc/machine-id /etc/machine-id \
    --proc /proc --dev /dev --tmpfs /tmp --tmpfs /run \
    "${graphics_mounts[@]}" \
    --perms 0700 --dir /tmp/r --perms 0700 --dir /tmp/home \
    --ro-bind "$app_dir" /build --ro-bind "$PWD/build" /test-bin \
    --ro-bind "$PWD/tests" /tests --chdir /tmp \
    "${noctalia_masks[@]}" \
    dbus-run-session -- bash -eu -o pipefail -c '
    umask 077
    for cli in noctalia noctalia-shell; do
        if [[ $1 == handoff && $cli == noctalia ]]; then
            [[ -x /usr/bin/noctalia ]] || { echo "Handoff requires /usr/bin/noctalia" >&2; exit 1; }
            continue
        fi
        if [[ -x /usr/bin/$cli ]]; then
            echo "Refusing to run with an executable Noctalia CLI: /usr/bin/$cli" >&2
            exit 1
        fi
    done
    if [[ $1 == handoff || $1 == control || $1 == smart-display || $1 == settings ]]; then
        export DBUS_SYSTEM_BUS_ADDRESS=unix:path=/tmp/r/no-system-bus
    fi
    kwin_wayland --virtual --width 1536 --height 960 --scale 1.25 --socket orbit-test \
        --no-lockscreen --no-global-shortcuts --no-kactivities >/tmp/kwin.log 2>&1 &
    compositor=$!
    for i in {1..100}; do
        [[ -S /tmp/r/orbit-test ]] && break
        kill -0 "$compositor" || { cat /tmp/kwin.log; exit 1; }
        sleep .05
    done
    test -S /tmp/r/orbit-test
    export WAYLAND_DISPLAY=orbit-test ISLAND_TEST_DISPLAY=orbit-test
    if [[ $1 == native ]]; then
        if [[ $2 == rust ]]; then
            python3 -B /tests/soak_native.py --from-config
        else
            python3 -B /tests/soak_native.py
        fi
    elif [[ $1 == handoff ]]; then
        python3 -B /tests/handoff.py
    elif [[ $1 == control ]]; then
        unset ISLAND_TEST_SOAK
        if [[ $2 == rust ]]; then
            exec bash /tests/control.sh rust
        fi
        exec bash /tests/control.sh
    elif [[ $1 == settings ]]; then
        unset ISLAND_TEST_SOAK
        if [[ $(</proc/1/comm) != bwrap || -e /dev/dri || ! -c /dev/udmabuf ||
              ! ${DBUS_SESSION_BUS_ADDRESS:-} =~ ^unix:path=(/tmp/[[:alnum:]_./-]+)(,guid=[[:xdigit:]]{32})?$ ||
              ! -S ${BASH_REMATCH[1]:-} ]]; then
            echo "Settings requires a private sandbox, private bus and no GPU nodes" >&2
            exit 1
        fi
        mkdir /tmp/font-test
        cc -std=c17 -Wall -Wextra -Wpedantic -Werror -I/src /tests/settings_font.c \
            /src/settings_font.c $(pkg-config --cflags --libs gtk4) -o /tmp/font-test/check
        ln -s /tmp/font-test/check /tmp/font-check
        G_DEBUG=fatal-warnings /tmp/font-check missing
        printf invalid >/tmp/font-test/Geist.ttf
        G_DEBUG=fatal-warnings /tmp/font-check invalid
        cp /build/Geist.ttf /tmp/font-test/Geist.ttf
        G_DEBUG=fatal-warnings /tmp/font-check bundled
        cc -std=c17 -Wall -Wextra -Wpedantic -Werror -I/src /tests/settings_theme.c \
            /src/settings_theme.c $(pkg-config --cflags --libs gtk4) -lm -o /tmp/theme-test
        ln -s /build/settings /tmp/settings
        G_DEBUG=fatal-warnings /tmp/theme-test
        exec python3 -B /tests/settings_window.py
    elif [[ $1 == smart-display ]]; then
        unset ISLAND_TEST_SOAK
        # Only use synthetic metrics, including for the live Home preview.
        export ISLAND_CONTROLS_PROC_ROOT=/tmp/metrics/proc ISLAND_CONTROLS_SYS_ROOT=/tmp/metrics/sys
        zone=$ISLAND_CONTROLS_SYS_ROOT/class/thermal/thermal_zone0
        mkdir -p "$ISLAND_CONTROLS_PROC_ROOT" "$zone"
        printf "MemTotal: 1000 kB\nMemAvailable: 360 kB\n" >"$ISLAND_CONTROLS_PROC_ROOT/meminfo"
        echo x86_pkg_temp >"$zone/type"
        echo 53000 >"$zone/temp"
        exec env G_DEBUG=fatal-warnings /test-bin/test-smart-display \
            -p /interaction/smart-display -p /interaction/performance-metrics
    elif [[ $1 == ui ]]; then
        G_DEBUG=fatal-warnings /build/test-interaction -p /interaction/soak | tee /tmp/ui.log
        grep -qx "ok 1 /interaction/soak" /tmp/ui.log
    else
        unset ISLAND_TEST_SOAK
        export G_DEBUG=fatal-warnings
        /test-bin/test-history
        /test-bin/test-interaction
        for motion in dynamic smooth quick off; do
            /build/orbit --smoke --demo-media --motion "$motion" --offset-y 0 --reserve-space
            /build/orbit --smoke --demo-media --motion "$motion"
            /build/orbit --smoke --motion "$motion" --no-calendar --notch-border
            /build/orbit --smoke --motion "$motion" --offset-y 0 --reserve-space
        done
    fi
' bash "$1" "${2:-c}"
