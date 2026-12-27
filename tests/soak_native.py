#!/usr/bin/env python3
"""Opt-in Native soak; run through tests/isolated-wayland.sh native, not directly."""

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


RUNTIME = Path("/tmp/r")
HOME = Path("/tmp/home")
ORBIT = Path("/build/orbit")
ORBIT_ARGS = (str(ORBIT), "--no-native-sound", "--no-tab-sources",
              "--app-notifications", "--notification-backend", "native")
BUS = "org.freedesktop.DBus"
BUS_PATH = "/org/freedesktop/DBus"
NOTIFY = "org.freedesktop.Notifications"
NOTIFY_PATH = "/org/freedesktop/Notifications"
NOTICE_COUNT = 96
REPLACEMENTS = 4
DEADLINE_MS = 900
PAUSE = 10
WAIT = 12


def require(ok, message):
    if not ok:
        raise RuntimeError(message)


def sandbox():
    required = {
        "XDG_RUNTIME_DIR": str(RUNTIME),
        "WAYLAND_DISPLAY": "orbit-test",
        "HOME": str(HOME),
        "ISLAND_TEST_SOAK": "1",
    }
    for name, value in required.items():
        require(os.environ.get(name) == value, f"requires {name}={value}")
    for device in ("/dev/snd", "/dev/input", "/dev/v4l", "/dev/bus/usb"):
        require(not os.path.lexists(device), f"{device} must be absent")
    require(not list(Path("/dev").glob("video*")), "video devices must be absent")
    require(Path("/proc/1/comm").read_text().strip() == "bwrap",
            "requires bwrap as PID 1 with an isolated /proc")
    mounts = {}
    for line in Path("/proc/self/mountinfo").read_text().splitlines():
        before, after = line.split(" - ", 1)
        mounts[Path(before.split()[4])] = after.split()[0]
    for root in (Path("/tmp"), Path("/run")):
        require(mounts.get(root) == "tmpfs", f"{root} must be a sandbox tmpfs")
        require(not any(root in p.parents for p in mounts), f"unexpected mount below {root}")
    for directory in (RUNTIME, HOME):
        require(directory.resolve() == directory and directory.is_dir(),
                f"requires a private directory at {directory}")
    require(stat.S_ISSOCK((RUNTIME / "orbit-test").lstat().st_mode),
            "private Wayland socket not found")
    require(ORBIT.is_file() and os.access(ORBIT, os.X_OK), f"requires executable {ORBIT}")
    for cli in ("noctalia", "noctalia-shell"):
        require(shutil.which(cli) is None, f"{cli} must not be executable in the sandbox")

    address = os.environ.get("DBUS_SESSION_BUS_ADDRESS", "")
    # No autolaunch, abstract sockets, TCP, or fallback addresses.
    match = re.fullmatch(r"unix:path=(/tmp/[A-Za-z0-9_./-]+)(?:,guid=[0-9a-fA-F]{32})?", address)
    require(match is not None, "requires an explicit private unix:path session bus under /tmp")
    socket = Path(match[1])
    require(socket.resolve() == socket and stat.S_ISSOCK(socket.lstat().st_mode),
            "session bus must be a socket inside the sandbox tmpfs")
    require(not os.environ.get("DBUS_SYSTEM_BUS_ADDRESS") and not os.environ.get("DISPLAY"),
            "system bus and X11 display overrides are not allowed")
    for name in ("XDG_CONFIG_HOME", "XDG_CACHE_HOME", "XDG_DATA_HOME", "XDG_STATE_HOME"):
        value = os.environ.get(name)
        if value:
            require(Path("/tmp") in Path(value).resolve().parents, f"{name} must stay under /tmp")

    rounds = os.environ.get("ORBIT_SOAK_ROUNDS", "30")
    require(re.fullmatch(r"[0-9]{1,2}", rounds) is not None and 1 <= int(rounds) <= 30,
            "ORBIT_SOAK_ROUNDS must be an integer from 1 to 30")
    return address, int(rounds)


def log(message):
    print(message, flush=True)


def wait_for(description, predicate, timeout=WAIT):
    end = time.monotonic() + timeout
    while True:
        result = predicate()
        if result:
            return result
        if time.monotonic() >= end:
            raise RuntimeError(f"timed out waiting for {description}")
        time.sleep(0.05)


def stop(proc):
    if proc is not None and proc.poll() is None:
        proc.terminate()
        try:
            proc.wait(timeout=3)
        except subprocess.TimeoutExpired:
            proc.kill()
            proc.wait(timeout=3)


def orbit_identity(pid, parent=None):
    proc = Path("/proc") / str(pid)
    try:
        fields = (proc / "stat").read_text().rsplit(")", 1)[1].split()
        if ((parent is None or int(fields[1]) == parent) and fields[0] != "Z"
                and os.path.samefile(proc / "exe", ORBIT)):
            return pid, fields[19]  # Start time also detects PID reuse.
    except (ProcessLookupError, FileNotFoundError):
        pass
    return None


def launch_orbit(env, *options):
    return subprocess.Popen([*ORBIT_ARGS, *options], env=env,
                            stdin=subprocess.DEVNULL, stdout=subprocess.DEVNULL)


def terminate_orbit(proc, bus, identity, *, supervised=False):
    require(proc.poll() is None, f"Orbit already exited before SIGTERM: {proc.returncode}")
    proc.terminate()
    status = proc.wait(timeout=WAIT)
    # orbit-watch handles the signal, reaps its child, and returns 128 + SIGTERM.
    expected = 128 + signal.SIGTERM if supervised else 0
    require(status == expected, f"Orbit exit status after SIGTERM: {status}, expected {expected}")
    wait_for("Orbit process to stop", lambda: orbit_identity(identity[0]) != identity)
    wait_for("notification name to become unowned", lambda: not bus.has_owner())


class PrivatePipeWire:
    def __init__(self, directory):
        self.proc = None
        self.env = {k: v for k, v in os.environ.items() if not k.startswith(("PIPEWIRE_", "SPA_"))}
        self.env.update(PIPEWIRE_RUNTIME_DIR=directory, PIPEWIRE_REMOTE="pipewire-0",
                        PULSE_SERVER=f"unix:{directory}/no-pulse-server")
        self.socket = Path(directory) / "pipewire-0"
        self.config = Path(directory) / "soak.conf"
        self.config.write_text("""\
context.properties = {
    core.daemon = true
    core.name = pipewire-0
    support.dbus = false
    context.num-data-loops = 0
}
context.modules = [
    { name = libpipewire-module-protocol-native }
    { name = libpipewire-module-metadata }
    { name = libpipewire-module-access }
]
""")

    def start(self):
        require(not self.socket.exists(), f"unexpected leftover PipeWire socket: {self.socket}")
        self.proc = subprocess.Popen(["pipewire", "-c", str(self.config)], env=self.env,
                                     stdin=subprocess.DEVNULL, stdout=subprocess.DEVNULL)

        def ready():
            require(self.proc.poll() is None, f"private PipeWire exited: {self.proc.returncode}")
            return self.socket.is_socket()

        wait_for("private PipeWire socket", ready)

    def stop(self):
        stop(self.proc)
        self.proc = None

    def verify_orbit(self, orbit):
        stable_since = None
        last = ""

        def one_client():
            nonlocal stable_since, last
            require(orbit.poll() is None, f"Orbit exited: {orbit.returncode}")
            require(self.proc.poll() is None, f"private PipeWire exited: {self.proc.returncode}")
            listing = subprocess.run(["pw-cli", "-r", "pipewire-0", "ls", "Client"],
                                     env=self.env, stdin=subprocess.DEVNULL, capture_output=True,
                                     text=True, timeout=3)
            names = re.findall(r'^\s*\*?\s*application\.name\s*=\s*"([^"]*)"',
                               listing.stdout, re.MULTILINE)
            count = sum(name.casefold() == "orbit" for name in names)
            last = f"returncode={listing.returncode}, application.name={names!r}, {listing.stderr.strip()}"
            require(count <= 1, f"duplicate Orbit PipeWire clients: {last}")
            if listing.returncode != 0 or count != 1:
                stable_since = None
                return False
            now = time.monotonic()
            if stable_since is None:
                stable_since = now
            return now - stable_since >= 0.2

        try:
            wait_for("exactly one stable Orbit application.name in pw-cli", one_client)
        except RuntimeError as exc:
            raise RuntimeError(f"{exc}; last listing: {last}") from exc


class Notifications:
    def __init__(self, address):
        # Import GI only after all sandbox checks.
        from gi.repository import Gio, GLib

        self.gio, self.glib = Gio, GLib
        self.connection = Gio.DBusConnection.new_for_address_sync(
            address, Gio.DBusConnectionFlags.AUTHENTICATION_CLIENT |
            Gio.DBusConnectionFlags.MESSAGE_BUS_CONNECTION, None, None)
        self.context = GLib.MainContext.default()
        self.owner = None
        self.closed = {}
        self.duplicates = set()
        self.subscription = None

    def call(self, target, path, interface, method, inputs=None, args=None, output="()"):
        return self.connection.call_sync(
            target, path, interface, method,
            self.glib.Variant(inputs, args) if inputs else None,
            self.glib.VariantType.new(output), self.gio.DBusCallFlags.NO_AUTO_START,
            2500, None).unpack()

    def owner_info(self):
        try:
            (owner,) = self.call(BUS, BUS_PATH, BUS, "GetNameOwner", "(s)", (NOTIFY,), "(s)")
            (pid,) = self.call(BUS, BUS_PATH, BUS, "GetConnectionUnixProcessID", "(s)", (owner,), "(u)")
            return owner, pid
        except self.glib.Error as exc:
            if self.gio.DBusError.get_remote_error(exc) == f"{BUS}.Error.NameHasNoOwner":
                return None
            raise

    def has_owner(self):
        (owned,) = self.call(BUS, BUS_PATH, BUS, "NameHasOwner", "(s)", (NOTIFY,), "(b)")
        return owned

    def watch_orbit(self, owner):
        self.owner = owner
        server = self.call(owner, NOTIFY_PATH, NOTIFY, "GetServerInformation", output="(ssss)")
        require(server[0] == "Orbit", f"unexpected Native server information: {server!r}")
        (capabilities,) = self.call(owner, NOTIFY_PATH, NOTIFY, "GetCapabilities", output="(as)")
        require({"actions", "body", "persistence"}.issubset(capabilities),
                f"missing Native center capabilities: {capabilities!r}")
        self.subscription = self.connection.signal_subscribe(
            owner, NOTIFY, "NotificationClosed", NOTIFY_PATH, None,
            self.gio.DBusSignalFlags.NONE, self.on_closed)

    def on_closed(self, _connection, _sender, _path, _interface, _signal, parameters):
        notice, reason = parameters.unpack()
        if notice in self.closed:
            self.duplicates.add(notice)
        self.closed[notice] = reason

    def drain(self):
        while self.context.pending():
            self.context.iteration(False)

    def all_closed(self, ids):
        self.drain()
        return ids <= self.closed.keys()

    def batch(self, round_number, start, end, expected):
        for index in range(start, end):
            notice = 0
            hints = {
                "suppress-sound": self.glib.Variant("b", True),
                "urgency": self.glib.Variant("y", index % 3),
                "transient": self.glib.Variant("b", index % 7 == 0),
            }
            for revision in range(REPLACEMENTS + 1):
                (returned,) = self.call(
                    self.owner, NOTIFY_PATH, NOTIFY, "Notify", "(susssasa{sv}i)",
                    (f"Orbit Soak {index % 8}", notice, "dialog-information",
                     f"Synthetic round {round_number} / notice {index}",
                     f"Update {revision} · notification deadline and replacement test",
                     ["default", "Open"] if index % 2 else [], hints, DEADLINE_MS), "(u)")
                require(returned != 0 and (not notice or returned == notice),
                        f"round {round_number}, notice {index}: invalid replacement {notice} → {returned}")
                notice = returned
            require(notice not in expected, f"notification ID reused in round {round_number}: {notice}")
            explicit = (index + 1) % 4 == 0
            expected[notice] = explicit
            if explicit:
                self.call(self.owner, NOTIFY_PATH, NOTIFY, "CloseNotification", "(u)", (notice,))
            if index % 8 == 0:
                self.drain()

    def verify_closed(self, expected):
        self.drain()
        missing = expected.keys() - self.closed.keys()
        extra = self.closed.keys() - expected.keys()
        wrong = {notice: reason for notice, reason in self.closed.items() if notice in expected
                 and reason not in ((3,) if expected[notice] else (1, 4))}
        require(not (missing or extra or wrong or self.duplicates),
                f"NotificationClosed mismatch: missing={sorted(missing)}, extra={sorted(extra)}, "
                f"wrong={wrong}, duplicates={sorted(self.duplicates)}")
        # A burst can overflow the server's bounded active queue (reason 4).
        expired = sum(reason == 1 for reason in self.closed.values())
        evicted = sum(reason == 4 for reason in self.closed.values())
        require(expired > 0, "no 900ms notification deadline expired")
        self.closed.clear()
        self.duplicates.clear()
        return expired, evicted

    def close(self):
        if self.subscription is not None:
            self.connection.signal_unsubscribe(self.subscription)
        self.connection.close_sync(None)


class Resources:
    def __init__(self):
        self.previous = {}
        self.hz = os.sysconf("SC_CLK_TCK")

    def sample(self, label, roots):
        rows = []
        now = time.monotonic()
        current = {}
        pending = [(name, pid, True) for name, pid in roots.items()]
        seen = set()
        while pending:
            name, pid, root = pending.pop(0)
            if pid in seen:
                continue
            seen.add(pid)
            proc = Path("/proc") / str(pid)
            try:
                # comm can contain spaces or parentheses; the last ')' ends it.
                fields = (proc / "stat").read_text().rsplit(")", 1)[1].split()
                if not root and fields[0] == "Z":
                    continue
                # Include reaped helpers; they can finish between /proc snapshots.
                ticks = sum(int(fields[i]) for i in (11, 12, 13, 14))
                pss = next(line.split()[1] for line in (proc / "smaps_rollup").read_text().splitlines()
                           if line.startswith("Pss:"))
                fds = len(list((proc / "fd").iterdir()))
                tasks = list((proc / "task").iterdir())
            except (ProcessLookupError, FileNotFoundError):
                if root:
                    raise
                continue  # A short-lived helper exited during sampling.
            key = (pid, fields[19])  # Include starttime to distinguish reused PIDs.
            previous = self.previous.get(key)
            cpu = ("n/a" if not previous else
                   f"{100 * (ticks - previous[0]) / self.hz / (now - previous[1]):.1f}%")
            current[key] = (ticks, now)
            rows.append(f"{name}[{pid}] fd={fds} PSS={pss}KiB CPU={ticks / self.hz:.2f}s ({cpu})")
            for task in tasks:
                try:
                    children = (task / "children").read_text().split()
                except (ProcessLookupError, FileNotFoundError):
                    continue
                pending.extend((f"{name}/child", int(child), False) for child in children)
        log(f"{label}: " + "; ".join(rows))
        self.previous = current


def check_initial_dnd(address, env):
    bus = Notifications(address)
    orbit = None
    try:
        require(not bus.has_owner(), f"{NOTIFY} must be unowned before launching Orbit")
        orbit = launch_orbit(env, "--app-dnd")

        def orbit_owner():
            require(orbit.poll() is None, f"Orbit with --app-dnd exited: {orbit.returncode}")
            info = bus.owner_info()
            identity = orbit_identity(orbit.pid, os.getpid())
            if info and info[1] == orbit.pid and identity:
                return info[0], identity
            return None

        owner_name, identity = wait_for("Orbit notification ownership with --app-dnd", orbit_owner)
        bus.watch_orbit(owner_name)
        (notice,) = bus.call(owner_name, NOTIFY_PATH, NOTIFY, "Notify", "(susssasa{sv}i)",
                             ("Orbit Soak", 0, "", "Initial app DND", "", [],
                              {"suppress-sound": bus.glib.Variant("b", True)}, 0), "(u)")
        require(notice != 0, "invalid notification ID with --app-dnd")
        bus.call(owner_name, NOTIFY_PATH, NOTIFY, "CloseNotification", "(u)", (notice,))
        wait_for("NotificationClosed with --app-dnd", lambda: bus.all_closed({notice}))
        require(bus.closed == {notice: 3} and not bus.duplicates,
                f"unexpected closes with --app-dnd: {bus.closed}, duplicates={bus.duplicates}")
        require(orbit_owner() == (owner_name, identity), "Native ownership changed with --app-dnd")
        terminate_orbit(orbit, bus, identity)
        log("PASS: initial --app-dnd owned the Native service and closed a notification")
    finally:
        try:
            stop(orbit)
        finally:
            bus.close()


def check_lock(env):
    diagnostic = "Orbit is already running for this Wayland display"
    for mode, options in (("normal", ()), ("--auto-restart", ("--auto-restart",))):
        second = subprocess.run([*ORBIT_ARGS, *options], env=env, stdin=subprocess.DEVNULL,
                                stdout=subprocess.DEVNULL, stderr=subprocess.PIPE,
                                text=True, timeout=WAIT)
        require(second.returncode == 2 and second.stderr.count(diagnostic) == 1,
                f"second Orbit ({mode}) did not fail once on the session lock: "
                f"status={second.returncode}, stderr={second.stderr.strip()!r}")


def soak(address, rounds):
    bus = Notifications(address)
    orbit = None
    try:
        with tempfile.TemporaryDirectory(prefix="soak-pw-", dir=RUNTIME) as directory:
            pipewire = PrivatePipeWire(directory)
            try:
                pipewire.start()
                check_initial_dnd(address, pipewire.env)
                require(not bus.has_owner(), f"{NOTIFY} must be unowned before launching Orbit")
                orbit = launch_orbit(pipewire.env, "--auto-restart")

                def orbit_owner():
                    require(orbit.poll() is None, f"orbit-watch exited: {orbit.returncode}")
                    info = bus.owner_info()
                    if info:
                        identity = orbit_identity(info[1], orbit.pid)
                        if identity:
                            return info[0], identity
                    return None

                original_owner = wait_for("Orbit child notification ownership", orbit_owner)
                owner_name, identity = original_owner
                orbit_pid = identity[0]
                watch_comm = Path("/proc") / str(orbit.pid) / "comm"
                wait_for("orbit-watch parent process name",
                         lambda: watch_comm.read_text().strip() == "orbit-watch")
                bus.watch_orbit(owner_name)
                pipewire.verify_orbit(orbit)
                log(f"Native owner: unowned → Orbit[{orbit_pid}] "
                    f"(orbit-watch[{orbit.pid}]); one Orbit PipeWire client")
                check_lock(pipewire.env)
                require(orbit_owner() == original_owner, "second Orbit disturbed the Native owner")
                log("PASS: normal and --auto-restart launches refused the held session lock")
                resources = Resources()

                def sample(label):
                    resources.sample(label, {"Orbit": orbit_pid, "orbit-watch": orbit.pid,
                                             "PipeWire": pipewire.proc.pid})

                sample("baseline")
                for round_number in range(1, rounds + 1):
                    require(orbit_owner() == original_owner, "Orbit child or Native ownership changed")
                    expected = {}
                    exercise = round_number == 1 or round_number % 5 == 0
                    if exercise:
                        pipewire.stop()
                        bus.batch(round_number, 0, NOTICE_COUNT // 2, expected)
                        pipewire.start()
                        pipewire.verify_orbit(orbit)
                        wait_for("first wave to close",
                                 lambda: bus.all_closed(expected.keys()))
                        log(f"round {round_number}: PipeWire restarted, one Orbit client")
                    bus.batch(round_number, NOTICE_COUNT // 2 if exercise else 0, NOTICE_COUNT, expected)
                    until = time.monotonic() + PAUSE
                    sample(f"round {round_number} burst")
                    while (remaining := until - time.monotonic()) > 0:
                        bus.drain()
                        require(orbit.poll() is None, f"orbit-watch exited: {orbit.returncode}")
                        if orbit_identity(orbit_pid, orbit.pid) != identity:
                            try:
                                status = orbit.wait(timeout=0.5)
                            except subprocess.TimeoutExpired:
                                status = "still running"
                            raise RuntimeError(f"Orbit child[{orbit_pid}] exited or changed during "
                                               f"the pause; orbit-watch status: {status}")
                        time.sleep(min(remaining, 0.1))
                    expired, evicted = bus.verify_closed(expected)
                    require(orbit_owner() == original_owner, "Orbit child or Native ownership changed")
                    pipewire.verify_orbit(orbit)
                    sample(f"round {round_number}/{rounds} settled ({expired} expired, {evicted} evicted)")

                terminate_orbit(orbit, bus, identity, supervised=True)
                log("PASS: SIGTERM stopped orbit-watch and Orbit and left the notification name unowned")
            finally:
                try:
                    stop(orbit)
                finally:
                    pipewire.stop()
    finally:
        bus.close()


if __name__ == "__main__":
    try:
        arguments = sandbox()
    except (OSError, RuntimeError) as error:
        sys.exit(f"REFUSED: {error}; use tests/isolated-wayland.sh native")
    if sys.argv[1:] == ["--from-config"]:
        # Only write after sandbox() verifies the private home and bus.
        config = HOME / ".config" / "orbit" / "config.toml"
        config.parent.mkdir(parents=True, exist_ok=True)
        with config.open("x", encoding="utf-8") as stream:
            stream.write('app_notifications = true\nnotification_backend = "native"\n'
                         'native_sound = false\ntab_sources = false\n')
        ORBIT_ARGS = (str(ORBIT),)
        log("Testing Native ownership from config.toml without notification flags")
    elif sys.argv[1:]:
        sys.exit("Unexpected test arguments")
    try:
        soak(*arguments)
    except Exception as error:
        print(f"FAIL: {error}", file=sys.stderr, flush=True)
        raise
