import base64
from datetime import datetime, timedelta, timezone
from importlib.util import module_from_spec, spec_from_file_location
from io import StringIO
import os
from pathlib import Path
import time
from types import SimpleNamespace as Namespace
import unittest
from unittest.mock import Mock


spec = spec_from_file_location(
    "orbit_agenda", Path(__file__).resolve().parents[1] / "src" / "orbit_agenda.py")
agenda = module_from_spec(spec)
spec.loader.exec_module(agenda)


class FixtureError(Exception):
    def __init__(self, domain, code):
        super().__init__("private calendar details")
        self.domain, self.code = domain, code

    def matches(self, domain, code):
        return (domain, code) == (self.domain, self.code)


class InstanceTime:
    def __init__(self, dt, all_day=False):
        self.dt = dt
        self.all_day = all_day

    def is_date(self):
        return self.all_day

    def is_null_time(self):
        return False

    def is_valid_time(self):
        return True

    def get_timezone(self):
        return self.dt.tzinfo

    def as_timet_with_zone(self, zone):
        assert zone is self.dt.tzinfo
        return int(self.dt.timestamp())

    def get_year(self):
        return self.dt.year

    def get_month(self):
        return self.dt.month

    def get_day(self):
        return self.dt.day

    def get_hour(self):
        return self.dt.hour

    def get_minute(self):
        return self.dt.minute

    def get_second(self):
        return self.dt.second


def occurrence(summary, start, end=None, *, all_day=False, cancelled=False):
    component = Namespace(get_summary=lambda: summary,
                          get_status=lambda: "CANCELLED" if cancelled else "CONFIRMED")
    return (component, InstanceTime(start, all_day),
            InstanceTime(start if end is None else end, all_day))


def calendar(*instances, selected=True, status="CONNECTED", open_error=None,
             query_error=None, denied_during_generate=False):
    source = Namespace()
    source.get_extension = Mock(return_value=Namespace(get_selected=lambda: selected))
    source.get_connection_status = lambda: status

    def generate(start, end, cancellable, callback, user_data):
        nonlocal status
        for instance in instances:
            assert callback(*instance, user_data, cancellable, None)
        if denied_during_generate:
            status = "AWAITING_CREDENTIALS"

    source.client = Namespace(
        generate_instances_sync=Mock(side_effect=generate),
        set_default_timezone=Mock(),
        get_object_list_as_comps_sync=Mock(return_value=(True, []), side_effect=query_error),
    )
    source.open_error = open_error
    return source


def fixture_apis(*sources, registry_error=None):
    def connect(source, source_type, wait_seconds, cancellable):
        if source.open_error:
            raise source.open_error
        return source.client

    registry = Namespace(list_enabled=Mock(return_value=list(sources)))
    client_error = Namespace(AUTHENTICATION_REQUIRED=1, AUTHENTICATION_FAILED=2,
                             PERMISSION_DENIED=3, UNSUPPORTED_AUTHENTICATION_METHOD=4)
    connection_status = Namespace(AWAITING_CREDENTIALS="AWAITING_CREDENTIALS",
                                  SSL_FAILED="SSL_FAILED")
    eds = Namespace(SOURCE_EXTENSION_CALENDAR="Calendar",
                    SourceRegistry=Namespace(new_sync=Mock(return_value=registry,
                                                           side_effect=registry_error)),
                    ClientError=client_error, SourceConnectionStatus=connection_status,
                    client_error_quark=lambda: "client")
    ecal = Namespace(Client=Namespace(connect_sync=Mock(side_effect=connect)),
                     ClientSourceType=Namespace(EVENTS="EVENTS"),
                     util_get_system_timezone=lambda: "system timezone")
    gio = Namespace(
        io_error_quark=lambda: "io",
        dbus_error_quark=lambda: "dbus",
        IOErrorEnum=Namespace(PERMISSION_DENIED=1),
        DBusError=Namespace(ACCESS_DENIED=1, AUTH_FAILED=2, SERVICE_UNKNOWN=3,
                            NAME_HAS_NO_OWNER=4, SPAWN_SERVICE_NOT_FOUND=5),
    )
    return (ecal, eds, gio, Namespace(Error=FixtureError),
            Namespace(PropertyStatus=Namespace(CANCELLED="CANCELLED")))


class AgendaTest(unittest.TestCase):
    def setUp(self):
        original_timezone = os.environ.get("TZ")

        def restore():
            if original_timezone is None:
                os.environ.pop("TZ", None)
            else:
                os.environ["TZ"] = original_timezone
            time.tzset()

        self.addCleanup(restore)
        self.set_timezone("UTC0")
        self.now = datetime(2026, 3, 7, 12).timestamp()

    def set_timezone(self, tz):
        os.environ["TZ"] = tz
        time.tzset()

    def run_fixture(self, apis):
        output = StringIO()
        agenda.run(output, loader=lambda: apis, now=self.now)
        return output.getvalue()

    def decode(self, output):
        status, *lines = output.splitlines()
        rows = []
        for line in lines:
            start, end, all_day, summary = line.split("\t")
            rows.append((int(start), int(end), int(all_day),
                         base64.b64decode(summary, validate=True).decode("utf-8")))
        return status, rows

    def test_unavailable_when_optional_dependency_or_selected_source_missing(self):
        output = StringIO()
        agenda.run(output, loader=Mock(side_effect=ImportError("private")))
        self.assertEqual(output.getvalue(), "UNAVAILABLE\n")
        apis = fixture_apis(calendar(selected=False))
        self.assertEqual(self.run_fixture(apis), "UNAVAILABLE\n")
        apis[0].Client.connect_sync.assert_not_called()
        apis[1].SourceRegistry.new_sync.return_value.list_enabled.assert_called_once_with("Calendar")
        self.assertEqual(self.run_fixture(fixture_apis(
            registry_error=FixtureError("dbus", 3))), "UNAVAILABLE\n")

    def test_selected_date_only(self):
        day = datetime(2027, 3, 8, tzinfo=timezone.utc)
        source = calendar(occurrence("Yesterday", day - timedelta(hours=2)),
                          occurrence("Overnight", day - timedelta(hours=1), day + timedelta(hours=1)),
                          occurrence("Meeting", day + timedelta(hours=14)),
                          occurrence("Tomorrow", day + timedelta(days=1)))
        output = StringIO()
        agenda.run(output, loader=lambda: fixture_apis(source), selected="2027-03-08")
        status, rows = self.decode(output.getvalue())
        self.assertEqual(status, "READY")
        self.assertEqual([row[3] for row in rows], ["Overnight", "Meeting"])

    def test_uses_generated_instances_and_filters_window_and_cancellations(self):
        today = datetime(2026, 3, 7, tzinfo=timezone.utc)
        seven_days = today + timedelta(days=7)
        first = today + timedelta(hours=15)
        other_zone = timezone(timedelta(hours=2))
        recurring = calendar(
            occurrence("Weekly", seven_days.astimezone(other_zone)),
            occurrence("  Team\nsync\tα  ", first, first + timedelta(minutes=10)),
            occurrence("canceled", today, cancelled=True),
            occurrence("ends at midnight", today - timedelta(hours=1), today),
            occurrence("starts outside", today + timedelta(days=8)),
            occurrence(None, today, today),
        )
        apis = fixture_apis(recurring)
        status, rows = self.decode(self.run_fixture(apis))
        self.assertEqual(status, "READY")
        self.assertEqual(rows, [
            (today.timestamp(), today.timestamp(), 0, ""),
            (first.timestamp(), (first + timedelta(minutes=10)).timestamp(), 0, "Team sync α"),
            (seven_days.timestamp(), seven_days.timestamp(), 0, "Weekly"),
        ])
        apis[0].Client.connect_sync.assert_called_once_with(recurring, "EVENTS", 4294967295, None)
        recurring.client.set_default_timezone.assert_called_once_with("system timezone")
        recurring.client.get_object_list_as_comps_sync.assert_not_called()

    def test_all_day_and_floating_times_follow_local_day_across_dst(self):
        self.set_timezone("EST5EDT,M3.2.0/2,M11.1.0/2")
        self.now = datetime(2026, 3, 7, 12).timestamp()
        sunday = datetime(2026, 3, 8)
        monday = datetime(2026, 3, 9)
        noon = sunday.replace(hour=12)
        status, rows = self.decode(self.run_fixture(fixture_apis(calendar(
            occurrence("All day", sunday.replace(tzinfo=timezone.utc),
                       monday.replace(tzinfo=timezone.utc), all_day=True),
            occurrence("floating", noon),
        ))))
        self.assertEqual(status, "READY")
        self.assertEqual(rows, [
            (sunday.timestamp(), monday.timestamp(), 1, "All day"),
            (noon.timestamp(), noon.timestamp(), 0, "floating"),
        ])
        self.assertEqual(rows[0][1] - rows[0][0], 23 * 3600)
        start, end = agenda.agenda_bounds(self.now)
        self.assertEqual(end - start, 8 * 86400 - 3600)

    def test_query_errors_are_not_reported_as_empty_calendars(self):
        empty = calendar()
        unavailable = calendar(query_error=FixtureError("unrelated", 1))
        locked = calendar(status="AWAITING_CREDENTIALS")
        expired = calendar(open_error=FixtureError("client", 1))
        late_auth = calendar(denied_during_generate=True)
        self.assertEqual(self.run_fixture(fixture_apis(empty)), "READY\n")
        self.assertEqual(empty.client.get_object_list_as_comps_sync.call_count, 1)
        self.assertEqual(self.run_fixture(fixture_apis(unavailable)), "ERROR\n")
        locked_apis = fixture_apis(locked)
        self.assertEqual(self.run_fixture(locked_apis), "DENIED\n")
        locked_apis[0].Client.connect_sync.assert_not_called()
        self.assertEqual(self.run_fixture(fixture_apis(expired, late_auth)), "DENIED\n")
        self.assertEqual(self.run_fixture(fixture_apis(empty, locked, unavailable)), "PARTIAL\n")

    def test_malformed_instance_does_not_hide_valid_rows(self):
        dt = datetime(2026, 3, 7, 12)
        status, rows = self.decode(self.run_fixture(fixture_apis(calendar(
            occurrence("bad", dt, dt - timedelta(hours=1)),
            occurrence("valid", dt),
        ))))
        self.assertEqual(status, "PARTIAL")
        self.assertEqual(rows, [(dt.timestamp(), dt.timestamp(), 0, "valid")])

    def test_revoked_source_discards_already_generated_instances(self):
        dt = datetime(2026, 3, 7, 12)

        def revoked():
            return calendar(occurrence("private", dt), denied_during_generate=True)

        self.assertEqual(self.run_fixture(fixture_apis(revoked())), "DENIED\n")
        valid = calendar(occurrence("valid", dt))
        status, rows = self.decode(self.run_fixture(fixture_apis(valid, revoked())))
        self.assertEqual(status, "PARTIAL")
        self.assertEqual(rows, [(dt.timestamp(), dt.timestamp(), 0, "valid")])

    def test_output_is_bounded_sorted_and_keeps_next_event(self):
        dawn = datetime(2026, 3, 7, 5)
        now = datetime.fromtimestamp(self.now)
        earlier = [occurrence("😀" * 1000, dawn + timedelta(seconds=i))
                   for i in range(agenda.MAX_EVENTS + 50)]
        first = now + timedelta(minutes=5)
        later = now + timedelta(hours=1)
        status, rows = self.decode(self.run_fixture(fixture_apis(
            calendar(occurrence("later", later), *reversed(earlier)),
        )))
        self.assertEqual(status, "PARTIAL")
        self.assertEqual(len(rows), agenda.MAX_EVENTS)
        self.assertEqual(rows[-1], (later.timestamp(), later.timestamp(), 0, "later"))

        status, rows = self.decode(self.run_fixture(fixture_apis(
            calendar(occurrence("later", later), *reversed(earlier)),
            calendar(occurrence("next", first)),
        )))
        self.assertEqual(status, "PARTIAL")
        self.assertEqual(len(rows), agenda.MAX_EVENTS)
        self.assertEqual(rows, sorted(rows))
        self.assertEqual(rows[-1], (first.timestamp(), first.timestamp(), 0, "next"))
        self.assertEqual(len(rows[0][3].encode()), agenda.MAX_SUMMARY_BYTES)


if __name__ == "__main__":
    unittest.main()
