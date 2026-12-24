#!/usr/bin/env python3
"""Read the Orbit agenda from Evolution Data Server, without a UI."""

import base64
from bisect import insort
from datetime import datetime, time, timedelta, timezone
import os
import re
import sys


MAX_EVENTS = 128
MAX_SUMMARY_BYTES = 256
NO_CONNECTION_WAIT = (1 << 32) - 1  # EDS's guint32 representation of -1
CONTROL_CHARS = re.compile(r"[\x00-\x1f\x7f-\x9f]")


def load_eds():
    import gi

    gi.require_version("ECal", "2.0")
    gi.require_version("EDataServer", "1.2")
    from gi.repository import ECal, EDataServer, Gio, GLib
    # ECal's typelib selects the matching ICalGLib ABI.
    from gi.repository import ICalGLib

    return ECal, EDataServer, Gio, GLib, ICalGLib


def agenda_bounds(now, days=8):
    today = datetime.fromtimestamp(now).date()
    # Use local midnights, not multiples of 86400 (the offset can change).
    return (int(datetime.combine(today, time.min).timestamp()),
            int(datetime.combine(today + timedelta(days=days), time.min).timestamp()))


def instance_timestamp(value, all_day):
    if value is None or value.is_null_time() or not value.is_valid_time():
        raise ValueError
    if not all_day:
        zone = value.get_timezone()
        if zone is not None:
            return int(value.as_timet_with_zone(zone))
    fields = (value.get_year(), value.get_month(), value.get_day())
    if not all_day:
        fields += (value.get_hour(), value.get_minute(), value.get_second())
    return int(datetime(*fields).timestamp())


def clean_summary(summary):
    # Bound the input processed as well as the encoded output.
    summary = CONTROL_CHARS.sub(" ", (summary or "")[:MAX_SUMMARY_BYTES * 4])
    utf8 = " ".join(summary.split()).encode("utf-8")
    return utf8[:MAX_SUMMARY_BYTES].decode("utf-8", "ignore").encode("utf-8")


class EventBuffer:
    def __init__(self, now):
        self.now = now
        self.rows = []
        self.next_event = None
        self.truncated = False

    def add(self, row):
        # EDS need not deliver instances in global chronological order.
        insort(self.rows, row)
        if len(self.rows) > MAX_EVENTS:
            self.rows.pop()
            self.truncated = True
        if row[0] >= self.now:
            self.keep_next(row)

    def keep_next(self, row):
        if self.next_event is None or row < self.next_event:
            self.next_event = row

    def merge(self, staged):
        # Merge the chronological prefix and the next-event candidate
        # separately; replacing a prefix row here could drop it unnecessarily.
        for row in staged.rows:
            self.add(row)
        if staged.next_event is not None:
            self.keep_next(staged.next_event)
        self.truncated |= staged.truncated

    def finish(self):
        if self.next_event is not None and self.next_event > self.rows[-1]:
            self.rows[-1] = self.next_event
        return self.rows


def error_status(exc, eds, gio, glib, *, registry=False):
    if isinstance(exc, PermissionError):
        return "DENIED"
    if isinstance(exc, glib.Error):
        if any(exc.matches(eds.client_error_quark(), code) for code in (
            eds.ClientError.AUTHENTICATION_REQUIRED,
            eds.ClientError.AUTHENTICATION_FAILED,
            eds.ClientError.PERMISSION_DENIED,
            eds.ClientError.UNSUPPORTED_AUTHENTICATION_METHOD,
        )) or exc.matches(gio.io_error_quark(), gio.IOErrorEnum.PERMISSION_DENIED):
            return "DENIED"
        if any(exc.matches(gio.dbus_error_quark(), code) for code in (
            gio.DBusError.ACCESS_DENIED, gio.DBusError.AUTH_FAILED,
        )):
            return "DENIED"
        if registry and any(exc.matches(gio.dbus_error_quark(), code) for code in (
            gio.DBusError.SERVICE_UNKNOWN, gio.DBusError.NAME_HAS_NO_OWNER,
            gio.DBusError.SPAWN_SERVICE_NOT_FOUND,
        )):
            return "UNAVAILABLE"
    return "ERROR"


def needs_credentials(source, eds):
    return source.get_connection_status() in (
        eds.SourceConnectionStatus.AWAITING_CREDENTIALS,
        eds.SourceConnectionStatus.SSL_FAILED,
    )


def collect(apis, now, days=8):
    ecal, eds, gio, glib, ical = apis
    extension = eds.SOURCE_EXTENSION_CALENDAR
    try:
        registry = eds.SourceRegistry.new_sync(None)
        sources = registry.list_enabled(extension)
    except Exception as exc:
        return error_status(exc, eds, gio, glib, registry=True), []

    start, end = agenda_bounds(now, days)
    # The backend's initial query can interpret floating DATE/DATE-TIME as
    # UTC. Pad the query, then enforce the exact local window on instances.
    query_start, query_end = start - 86400, end + 86400
    query_format = "%Y%m%dT%H%M%SZ"
    start_utc = datetime.fromtimestamp(query_start, timezone.utc).strftime(query_format)
    end_utc = datetime.fromtimestamp(query_end, timezone.utc).strftime(query_format)
    query = f'(occur-in-time-range? (make-time "{start_utc}") (make-time "{end_utc}"))'
    local_zone = ecal.util_get_system_timezone()

    events = EventBuffer(now)
    failures = set()
    readable = False

    for source in sources or ():
        staged = EventBuffer(now)
        called = False
        malformed = False

        def add_instance(component, instance_start, instance_end, *_unused):
            nonlocal called, malformed
            called = True
            try:
                if component.get_status() == ical.PropertyStatus.CANCELLED:
                    return True
                all_day = instance_start.is_date()
                begin = instance_timestamp(instance_start, all_day)
                finish = instance_timestamp(instance_end, all_day)
                if finish < begin or (all_day and finish == begin):
                    raise ValueError
                if begin < end and (finish > start or begin == start):
                    staged.add((begin, finish, int(all_day),
                                clean_summary(component.get_summary())))
            except Exception:
                # Do not let PyGObject print exceptions from the callback.
                malformed = True
            return True

        try:
            if not source.get_extension(extension).get_selected():
                continue
            if needs_credentials(source, eds):
                failures.add("DENIED")
                continue
            # Don't wait for a remote login. Never create a
            # credentials prompter or respond to credentials-required.
            client = ecal.Client.connect_sync(
                source, ecal.ClientSourceType.EVENTS, NO_CONNECTION_WAIT, None)
            if local_zone is not None:
                client.set_default_timezone(local_zone)
            client.generate_instances_sync(query_start, query_end, None, add_instance, None)
            if needs_credentials(source, eds):
                failures.add("DENIED")
                continue
            if not called:
                # generate_instances_sync() returns void and silently treats
                # a failed backend query like an empty calendar.
                success, _ = client.get_object_list_as_comps_sync(query, None)
                if not success:
                    failures.add("DENIED" if needs_credentials(source, eds) else "ERROR")
                    continue
            if needs_credentials(source, eds):
                failures.add("DENIED")
                continue
            events.merge(staged)
            if malformed:
                failures.add("ERROR")
            readable = True
        except Exception as exc:
            failures.add(error_status(exc, eds, gio, glib))

    if readable:
        return ("PARTIAL" if failures or events.truncated else "READY"), events.finish()
    if failures:
        return ("DENIED" if failures == {"DENIED"} else "ERROR"), []
    return "UNAVAILABLE", []


def run(output, *, loader=load_eds, now=None, selected=None):
    try:
        apis = loader()
    except (ImportError, ValueError):
        status, rows = "UNAVAILABLE", []
    except Exception:
        status, rows = "ERROR", []
    else:
        try:
            if selected is not None:
                day = datetime.strptime(selected, "%Y-%m-%d")
                status, rows = collect(apis, day.timestamp(), 1)
            else:
                status, rows = collect(apis, datetime.now().timestamp() if now is None else now)
        except Exception:
            status, rows = "ERROR", []

    output.write(f"{status}\n")
    for begin, finish, all_day, summary in rows:
        encoded = base64.b64encode(summary).decode("ascii")
        output.write(f"{begin}\t{finish}\t{all_day}\t{encoded}\n")


def main():
    # Reserve stdout for protocol data, and discard native library diagnostics
    # too: they may contain source names, addresses, or calendar contents.
    with os.fdopen(os.dup(1), "w", encoding="ascii", newline="\n") as output:
        with open(os.devnull, "wb") as null:
            os.dup2(null.fileno(), 1)
            os.dup2(null.fileno(), 2)
        run(output, selected=sys.argv[1] if len(sys.argv) > 1 else None)


if __name__ == "__main__":
    main()
