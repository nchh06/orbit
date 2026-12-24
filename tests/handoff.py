#!/usr/bin/env python3
"""Check Native ownership with a real Noctalia on a private bus and display."""

import os
from pathlib import Path
import re
import shutil
import signal
import stat
import subprocess
import sys
import tempfile
import time

from soak_native import (
    BUS, BUS_PATH, HOME, NOTIFY, NOTIFY_PATH, ORBIT, RUNTIME, WAIT,
    Notifications, PrivatePipeWire, launch_orbit, log, orbit_identity,
    require, stop, terminate_orbit, wait_for,
)


NOCTALIA = Path("/usr/bin/noctalia")
HANDOFF = "--allow-noctalia-handoff"
NOCTALIA_WAIT = 20
ALLOW_REPLACEMENT = 1
DO_NOT_QUEUE = 4


def sandbox():
    # The soak guard rejects both Noctalia executables. Keep that guard intact.
    required = {
        "PATH": "/usr/bin",
        "HOME": str(HOME),
        "XDG_RUNTIME_DIR": str(RUNTIME),
        "WAYLAND_DISPLAY": "orbit-test",
        "ISLAND_TEST_DISPLAY": "orbit-test",
        "ISLAND_TEST_SOAK": "1",
        "DBUS_SYSTEM_BUS_ADDRESS": "unix:path=/tmp/r/no-system-bus",
    }
    for name, value in required.items():
        require(os.environ.get(name) == value, f"requires {name}={value}")
    for name in ("DISPLAY", "HYPRLAND_INSTANCE_SIGNATURE", "XDG_CONFIG_HOME",
                 "XDG_CACHE_HOME", "XDG_DATA_HOME", "XDG_STATE_HOME"):
        require(not os.environ.get(name), f"{name} must be unset")
    require(Path("/proc/1/comm").read_text().strip() == "bwrap",
            "requires bwrap as PID 1 with an isolated /proc")
    mounts = {}
    for line in Path("/proc/self/mountinfo").read_text().splitlines():
        before, after = line.split(" - ", 1)
        mounts[Path(before.split()[4])] = after.split()[0]
    for root in (Path("/tmp"), Path("/run")):
        require(mounts.get(root) == "tmpfs", f"{root} must be a sandbox tmpfs")
        require(not any(root in p.parents for p in mounts), f"unexpected mount below {root}")
    for directory in (HOME, RUNTIME):
        require(directory.resolve() == directory and directory.is_dir(),
                f"requires a private directory at {directory}")
    for device in ("/dev/snd", "/dev/input", "/dev/v4l", "/dev/bus/usb"):
        require(not os.path.lexists(device), f"{device} must be absent")
    require(not list(Path("/dev").glob("video*")), "video devices must be absent")
    require(stat.S_ISSOCK((RUNTIME / "orbit-test").lstat().st_mode),
            "private Wayland socket not found")
    require(not os.path.lexists(RUNTIME / "no-system-bus"), "system bus must be absent")
    require(ORBIT.is_file() and os.access(ORBIT, os.X_OK), f"requires executable {ORBIT}")
    require(shutil.which("noctalia") == str(NOCTALIA), f"requires executable {NOCTALIA}")
    require(shutil.which("noctalia-shell") is None, "noctalia-shell must be masked")

    address = os.environ.get("DBUS_SESSION_BUS_ADDRESS", "")
    # Refuse autolaunch, abstract sockets, TCP and fallback addresses.
    match = re.fullmatch(r"unix:path=(/tmp/[A-Za-z0-9_./-]+)(?:,guid=[0-9a-fA-F]{32})?", address)
    require(match is not None, "requires an explicit private unix:path session bus under /tmp")
    socket = Path(match[1])
    require(socket.resolve() == socket and stat.S_ISSOCK(socket.lstat().st_mode),
            "session bus must be a socket inside the sandbox tmpfs")
    return address


def noctalia_identity(pid):
    proc = Path("/proc") / str(pid)
    try:
        fields = (proc / "stat").read_text().rsplit(")", 1)[1].split()
        if (fields[0] != "Z" and int(fields[1]) == os.getpid()
                and os.path.samefile(proc / "exe", NOCTALIA)):
            return pid, fields[19]
    except (ProcessLookupError, FileNotFoundError):
        pass
    return None


def orbit_owner(bus, orbit):
    def ready():
        require(orbit.poll() is None, f"Orbit exited: {orbit.returncode}")
        info = bus.owner_info()
        identity = orbit_identity(orbit.pid, os.getpid())
        return (info, identity) if info and info[1] == orbit.pid and identity else None

    (owner, _), identity = wait_for("the launched Orbit to own notifications", ready)
    server = bus.call(owner, NOTIFY_PATH, NOTIFY, "GetServerInformation", output="(ssss)")
    require(server[0] == "Orbit", f"unexpected Native server name: {server[0]!r}")
    return identity


def check_no_takeover(bus, pipewire, expected_owner, *options):
    changes = []

    def owner_changed(_connection, _sender, _path, _interface, _signal, parameters):
        changes.append(parameters.unpack())

    subscription = bus.connection.signal_subscribe(
        BUS, BUS, "NameOwnerChanged", BUS_PATH, NOTIFY,
        bus.gio.DBusSignalFlags.NONE, owner_changed)
    orbit = None
    try:
        # The synchronous lookup orders the signal subscription before launch.
        require(bus.owner_info() == expected_owner, "unexpected owner before Orbit launch")
        orbit = launch_orbit(pipewire.env, *options)
        pipewire.verify_orbit(orbit)

        def owner_unchanged():
            require(bus.owner_info() == expected_owner, "Orbit displaced the existing receiver")
            bus.drain()
            require(not changes, f"notification ownership changed: {changes!r}")

        # PipeWire confirms startup made progress; allow the receiver setup to run
        # and keep watching through a clean exit to catch transient takeovers.
        until = time.monotonic() + 2
        while time.monotonic() < until:
            require(orbit.poll() is None, f"Orbit exited: {orbit.returncode}")
            owner_unchanged()
            time.sleep(0.05)
        require(orbit.poll() is None, f"Orbit exited: {orbit.returncode}")
        orbit.terminate()
        status = orbit.wait(timeout=WAIT)
        require(status == 0, f"Orbit exit status after SIGTERM: {status}")
        owner_unchanged()
    finally:
        try:
            stop(orbit)
        finally:
            bus.connection.signal_unsubscribe(subscription)


def check_free_and_other(bus, pipewire):
    require(not bus.has_owner(), f"{NOTIFY} must start unowned")
    for options in ((), (HANDOFF,)):
        orbit = launch_orbit(pipewire.env, *options)
        try:
            terminate_orbit(orbit, bus, orbit_owner(bus, orbit))
        finally:
            stop(orbit)
    log("PASS: Orbit took and released a free notification name with and without opt-in")

    # An unrelated receiver willing to be replaced tests Orbit's identity check,
    # without serving or sending any notification contents.
    (reply,) = bus.call(BUS, BUS_PATH, BUS, "RequestName", "(su)",
                        (NOTIFY, ALLOW_REPLACEMENT | DO_NOT_QUEUE), "(u)")
    require(reply == 1, "could not claim the notification name for the test client")
    try:
        owner = (bus.connection.get_unique_name(), os.getpid())
        check_no_takeover(bus, pipewire, owner)
        check_no_takeover(bus, pipewire, owner, HANDOFF)
        log("PASS: Orbit left an unrelated receiver in place with and without opt-in")
    finally:
        bus.call(BUS, BUS_PATH, BUS, "ReleaseName", "(s)", (NOTIFY,), "(u)")


def check_handoff(bus, pipewire):
    require(not bus.has_owner(), "notification name must be free before starting Noctalia")
    noctalia = subprocess.Popen([str(NOCTALIA)],
                                env=dict(pipewire.env, XDG_CURRENT_DESKTOP="Hyprland"),
                                stdin=subprocess.DEVNULL)
    try:
        def private_owner(expected_identity=None):
            require(noctalia.poll() is None, f"private Noctalia exited: {noctalia.returncode}")
            identity = noctalia_identity(noctalia.pid)
            if expected_identity is not None:
                require(identity == expected_identity, "the original private Noctalia changed")
            info = bus.owner_info()
            return (info, identity) if info and info[1] == noctalia.pid and identity else None

        original_owner, identity = wait_for("private Noctalia notification ownership",
                                            private_owner, NOCTALIA_WAIT)
        check_no_takeover(bus, pipewire, original_owner)
        log("PASS: Orbit left the launched Noctalia in place without opt-in")

        # A third launch proves SIGKILL did not leave a stale Orbit session lock
        # or handoff guard. Each return must be to the original Noctalia process.
        for sig in (signal.SIGTERM, signal.SIGKILL, signal.SIGTERM):
            orbit = launch_orbit(pipewire.env, HANDOFF)
            try:
                orbit_owner(bus, orbit)
                require(noctalia_identity(noctalia.pid) == identity, "private Noctalia was replaced")
                require(orbit.poll() is None, f"Orbit exited before {sig.name}: {orbit.returncode}")
                orbit.send_signal(sig)
                status = orbit.wait(timeout=WAIT)
                expected = 0 if sig == signal.SIGTERM else -sig
                require(status == expected, f"Orbit exit status after {sig.name}: {status}")
                wait_for("notification ownership to return to the original private Noctalia",
                         lambda: private_owner(identity), NOCTALIA_WAIT)
                log(f"PASS: Orbit owned notifications; {sig.name} returned ownership to "
                    f"the same Noctalia [{noctalia.pid}]")
            finally:
                stop(orbit)
        log("PASS: Orbit could start and take ownership again after SIGKILL")
    finally:
        stop(noctalia)


def run(address):
    bus = Notifications(address)
    try:
        with tempfile.TemporaryDirectory(prefix="handoff-pw-", dir=RUNTIME) as directory:
            pipewire = PrivatePipeWire(directory)
            try:
                pipewire.start()
                check_free_and_other(bus, pipewire)
                check_handoff(bus, pipewire)
            finally:
                pipewire.stop()
    finally:
        bus.close()


if __name__ == "__main__":
    try:
        address = sandbox()
    except (OSError, RuntimeError) as error:
        sys.exit(f"REFUSED: {error}; use tests/isolated-wayland.sh handoff")
    try:
        run(address)
    except Exception as error:
        print(f"FAIL: {error}", file=sys.stderr, flush=True)
        raise
