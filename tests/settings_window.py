import hashlib
import json
import os
from pathlib import Path
import stat
import subprocess
import sys
import tempfile

# Never connect to a user's desktop or start an overlay outside the test sandbox.
if (Path("/proc/1/comm").read_text().strip() != "bwrap" or Path("/dev/dri").exists()
        or os.environ.get("XDG_RUNTIME_DIR") != "/tmp/r"
        or os.environ.get("WAYLAND_DISPLAY") != "orbit-test"
        or not os.environ.get("DBUS_SESSION_BUS_ADDRESS", "").startswith("unix:path=/tmp/")):
    sys.exit("Run bash tests/isolated-wayland.sh settings rust instead")

from soak_native import BUS, BUS_PATH, NOTIFY, ORBIT, RUNTIME, orbit_identity, require, stop, wait_for
from gi.repository import Gio, GLib

APP_ID = "org.nchh06.Orbit.Settings"
KWIN = "org.kde.KWin"
SCRIPTING = "org.kde.kwin.Scripting"
REPORT_IFACE = "org.nchh06.Orbit.SettingsTest"
REPORT_PATH = "/org/nchh06/Orbit/SettingsTest"
display = RUNTIME / os.environ["WAYLAND_DISPLAY"]
control = "io.github.nchh06.Orbit.Control1.d" + hashlib.sha256(os.fsencode(display)).hexdigest()
forbidden = (NOTIFY, control)
bus = Gio.bus_get_sync(Gio.BusType.SESSION, None)
context = GLib.MainContext.default()


def call(name, path, iface, method, signature=None, args=()):
    return bus.call_sync(name, path, iface, method,
                         GLib.Variant(signature, args) if signature else None,
                         None, Gio.DBusCallFlags.NO_AUTO_START, 2000, None).unpack()


def drain():
    while context.pending():
        context.iteration(False)


def has_owner(name):
    return call(BUS, BUS_PATH, BUS, "NameHasOwner", "(s)", (name,))[0]


def orbit_pids():
    result = set()
    for path in Path("/proc").iterdir():
        if path.name.isdecimal():
            try:
                if orbit_identity(int(path.name)):
                    result.add(int(path.name))
            except PermissionError:
                # The sandbox supervisor may not expose its executable.
                if path.name != "1":
                    raise
    return result


def config_snapshot():
    # Also catch new backup/lock files, temp-file churn and replacement with
    # byte-identical data, without treating ordinary read access as a write.
    snapshot = {}
    for path in (config, *config.rglob("*")):
        info = path.lstat()
        data = path.read_bytes() if stat.S_ISREG(info.st_mode) else None
        snapshot[path.relative_to(config)] = (info.st_ino, info.st_mode,
                                             info.st_mtime_ns, info.st_ctime_ns, data)
    return snapshot


def no_overlay():
    for name in forbidden:
        require(not has_owner(name), f"unexpected owner of {name}")
    drain()
    require(not owner_changes, f"overlay or notification ownership changed: {owner_changes!r}")
    require(not list(RUNTIME.glob("dynamic-island-*.lock")), "Settings used an overlay session lock")


def probe_windows(close=False):
    global probe_number
    # Ask the private compositor, not GTK, how many Settings toplevels it
    # manages. Close via the compositor to exercise a normal Wayland close.
    reports.clear()
    probe.write_text(f"""
const windows = workspace.windowList().filter(w => w.normalWindow && !w.deleted &&
    (String(w.desktopFileName).toLowerCase() === "{APP_ID.lower()}" ||
     String(w.resourceClass).toLowerCase() === "{APP_ID.lower()}"));
callDBus("{bus.get_unique_name()}", "{REPORT_PATH}", "{REPORT_IFACE}", "Windows",
    JSON.stringify(windows.map(w => [w.pid, String(w.internalId)])));
{"if (windows.length === 1) windows[0].closeWindow();" if close else ""}
""")
    probe_number += 1
    name = f"orbit-settings-probe-{probe_number}"
    script_id, = call(KWIN, "/Scripting", SCRIPTING, "loadScript", "(ss)", (str(probe), name))
    require(script_id >= 0, "KWin did not load the Settings window probe")
    try:
        call(KWIN, f"/Scripting/Script{script_id}", "org.kde.kwin.Script", "run")

        def reported():
            drain()
            return reports

        return wait_for("KWin window probe result", reported, timeout=2)[0]
    finally:
        call(KWIN, "/Scripting", SCRIPTING, "unloadScript", "(s)", (name,))


def on_windows(_bus, _sender, _path, _iface, _method, params, invocation):
    reports.append(json.loads(params.unpack()[0]))
    invocation.return_value(None)


def on_owner_changed(_bus, _sender, _path, _iface, _signal, params):
    change = params.unpack()
    if change[0] in forbidden:
        owner_changes.append(change)


def settings_case(label):
    before = config_snapshot()
    require(not has_owner(APP_ID) and not orbit_pids(), "Orbit already running before launch")
    no_overlay()
    with (work / "settings.log").open("w+") as log:
        primary = subprocess.Popen([ORBIT, "settings"], stdout=log, stderr=subprocess.STDOUT)
        try:
            def ready():
                require(primary.poll() is None, f"Settings exited during {label} launch")
                return has_owner(APP_ID)

            wait_for(f"{label} Settings application owner", ready, timeout=8)
            owner, = call(BUS, BUS_PATH, BUS, "GetNameOwner", "(s)", (APP_ID,))
            owner_pid, = call(BUS, BUS_PATH, BUS, "GetConnectionUnixProcessID", "(s)", (owner,))
            require(owner_pid == primary.pid, "another process owns the Settings application")
            windows = wait_for(f"{label} Settings window", probe_windows, timeout=8)
            require(len(windows) == 1 and windows[0][0] == primary.pid,
                    f"expected one Settings window for PID {primary.pid}, got {windows!r}")
            require(orbit_pids() == {primary.pid}, "expected exactly the Settings process after opening")
            no_overlay()
            require(config_snapshot() == before, f"Settings changed {label} config on open")

            remote = subprocess.run([ORBIT, "settings"], capture_output=True, text=True, timeout=5)
            require(remote.returncode == 0, f"second activation failed: {remote.stderr}")
            require(primary.poll() is None and orbit_pids() == {primary.pid},
                    "second activation did not leave exactly the original Orbit process")
            require(call(BUS, BUS_PATH, BUS, "GetNameOwner", "(s)", (APP_ID,)) == (owner,),
                    "second activation changed the Settings owner")
            no_overlay()
            require(probe_windows(close=True) == windows, "second activation changed the Settings window")
            require(primary.wait(timeout=8) == 0, "Settings did not exit cleanly on window close")
            wait_for("Settings owner and window to disappear",
                     lambda: not has_owner(APP_ID) and not probe_windows(), timeout=6)
            require(not orbit_pids(), "Orbit process stayed behind after closing Settings")
            no_overlay()
            require(config_snapshot() == before, f"Settings changed {label} config on activation or exit")
        except Exception:
            log.seek(0)
            print(log.read(), end="", file=sys.stderr)
            raise
        finally:
            stop(primary)
    print(f"ok: isolated Orbit Settings ({label} config)", flush=True)


reports = []
owner_changes = []
probe_number = 0
report = Gio.DBusNodeInfo.new_for_xml(f"""
<node><interface name="{REPORT_IFACE}"><method name="Windows">
  <arg type="s" direction="in"/>
</method></interface></node>
""")
bus.register_object(REPORT_PATH, report.interfaces[0], on_windows, None, None)
bus.signal_subscribe(BUS, BUS, "NameOwnerChanged", BUS_PATH, None,
                     Gio.DBusSignalFlags.NONE, on_owner_changed)
wait_for("private KWin service", lambda: has_owner(KWIN), timeout=5)

with tempfile.TemporaryDirectory(prefix="orbit-settings-", dir="/tmp") as directory:
    work = Path(directory)
    probe = work / "windows.js"
    for part in ("config", "cache", "data", "state"):
        (work / part).mkdir()
        os.environ[f"XDG_{part.upper()}_HOME"] = str(work / part)
    config = work / "config"
    settings_case("missing")
    (config / "orbit").mkdir()
    prefs = config / "orbit" / "config.toml"
    prefs.write_text('compact_performance_metrics = "gpu,cpu-temp"\n')
    settings_case("ordered card metrics")
    prefs.write_text('compact_performance_metrics = ""\n')
    settings_case("empty card metrics")
    prefs.write_text("motion = [\n")
    # Leave the malformed file writable so a destructive rewrite is detectable.
    settings_case("malformed")
