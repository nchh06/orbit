use super::*;
use std::ffi::CStr;
use std::sync::atomic::{AtomicUsize, Ordering};

#[test]
fn argument_owners_survive_compaction() {
    let args = [
        OsString::from("orbit"),
        OsString::from("--smoke"),
        OsString::new(),
        OsString::from_vec(vec![0xff, b' ']),
    ];
    let status = with_argv(args.into_iter(), |argc, argv| {
        assert_eq!(argc, 4);
        // SAFETY: with_argv lends four writable C strings and a trailing
        // null pointer for this call. Simulate GLib consuming one option.
        unsafe {
            let table = std::slice::from_raw_parts_mut(argv, 5);
            assert!(table[4].is_null());
            table.copy_within(2..5, 1);
            assert!(table[3].is_null());
            assert_eq!(CStr::from_ptr(table[1]).to_bytes(), b"");
            assert_eq!(CStr::from_ptr(table[2]).to_bytes(), b"\xff ");
            *table[2] = b'x' as c_char;
            assert_eq!(CStr::from_ptr(table[2]).to_bytes(), b"x ");
        }
        143
    });
    assert_eq!(status, Some(143));
}

#[test]
fn invalid_arguments_never_reach_c() {
    for args in [
        vec![],
        vec![OsString::from("orbit"), OsString::from("a\0b")],
    ] {
        assert_eq!(with_argv(args.into_iter(), |_, _| unreachable!()), None);
    }
}

#[test]
fn reload_diagnostic_is_bounded_nul_terminated_and_utf8() {
    for (cap, expected) in [(0, ""), (1, ""), (4, "ab"), (5, "abé"), (8, "abéc")] {
        let mut buffer = [0xff_u8; 8];
        // SAFETY: the buffer is writable for cap bytes and outlives the call.
        unsafe { write_error(buffer.as_mut_ptr().cast(), cap, "abéc") };
        if cap > 0 {
            assert_eq!(
                CStr::from_bytes_until_nul(&buffer[..cap]).unwrap().to_str(),
                Ok(expected)
            );
        }
        assert!(buffer[cap..].iter().all(|&byte| byte == 0xff));
    }
    // SAFETY: a null buffer is supported and is not dereferenced.
    unsafe { write_error(ptr::null_mut(), 1, "unused") };
}

#[test]
fn native_reload_validation_returns_live_options_and_diagnostics() {
    let validate = |args: &[&str]| {
        check_reload(
            std::iter::once("orbit")
                .chain(args.iter().copied())
                .map(OsString::from)
                .collect(),
        )
    };
    let live = validate(&[
        "--background-color=#112233",
        "--accent-color=#445566",
        "--background-opacity=85",
        "--notch-border",
        "--cover-accent",
        "--volume-step=8",
    ])
    .unwrap();
    // C tags explicit colors and disables cover accents when accent is set.
    assert_eq!(live.background_rgb, 0x0111_2233);
    assert_eq!(live.accent_rgb, 0x0144_5566);
    assert_eq!(live.background_opacity, 85);
    assert_eq!(live.notch_border, 1);
    assert_eq!(live.cover_accent, 0);
    assert_eq!(live.volume_step, 8);
    assert!(
        validate(&["--motion=invalid"])
            .err()
            .unwrap()
            .contains("--motion")
    );
}

// Exercise GLib's destroy-notify contract without starting GTK or touching
// the desktop. The application currently keeps its event callbacks in C.
unsafe extern "C" {
    fn g_main_context_new() -> *mut c_void;
    fn g_main_context_iteration(context: *mut c_void, may_block: c_int) -> c_int;
    fn g_main_context_unref(context: *mut c_void);
    fn g_idle_source_new() -> *mut c_void;
    fn g_source_set_callback(
        source: *mut c_void,
        callback: extern "C" fn(*mut c_void) -> c_int,
        data: *mut c_void,
        destroy: extern "C" fn(*mut c_void),
    );
    fn g_source_attach(source: *mut c_void, context: *mut c_void) -> u32;
    fn g_source_destroy(source: *mut c_void);
    fn g_source_unref(source: *mut c_void);
}

#[derive(Default)]
struct Counts {
    calls: AtomicUsize,
    drops: AtomicUsize,
}

extern "C" fn dispatch(data: *mut c_void) -> c_int {
    // SAFETY: GLib keeps the callback data alive through dispatch.
    let counts = unsafe { &*data.cast::<Counts>() };
    counts.calls.fetch_add(1, Ordering::Relaxed);
    0 // G_SOURCE_REMOVE
}

extern "C" fn release(data: *mut c_void) {
    // SAFETY: the source owns exactly one Arc reference passed by into_raw.
    let counts = unsafe { std::sync::Arc::from_raw(data.cast::<Counts>()) };
    counts.drops.fetch_add(1, Ordering::Relaxed);
}

#[test]
fn glib_releases_callback_data_on_completion_and_cancellation() {
    use std::sync::Arc;
    for cancel in [false, true] {
        let counts = Arc::new(Counts::default());
        // SAFETY: the private context and source are created, driven and
        // released here on one thread. Neither callback can panic.
        unsafe {
            let context = g_main_context_new();
            let source = g_idle_source_new();
            let data = Arc::into_raw(counts.clone()).cast_mut().cast();
            g_source_set_callback(source, dispatch, data, release);
            g_source_attach(source, context);
            if cancel {
                g_source_destroy(source);
            }
            g_source_unref(source);
            g_main_context_iteration(context, 0);
            g_main_context_iteration(context, 0);
            g_main_context_unref(context);
        }
        assert_eq!(counts.calls.load(Ordering::Relaxed), usize::from(!cancel));
        assert_eq!(counts.drops.load(Ordering::Relaxed), 1);
        assert_eq!(Arc::strong_count(&counts), 1);
    }
}

#[test]
fn native_parser_accepts_catalog_defaults_and_checks_control_limits() {
    use crate::config::settings::{self, Domain, Kind};
    let mut defaults = vec![OsString::from("orbit")];
    for item in settings::all() {
        let name = item.name();
        let check = |value: &str, expected| {
            let arg = format!("--{name}={value}");
            let result = check_reload(vec!["orbit".into(), arg.clone().into()]);
            assert_eq!(result.is_ok(), expected, "{arg}: {:?}", result.err());
        };
        let default = match item.kind {
            Kind::Bool => continue, // Omission is the native default in either polarity.
            Kind::Range(default, min, max) => {
                assert!((min..=max).contains(&default), "{name}");
                for limit in [min, max] {
                    check(&limit.to_string(), true);
                }
                check(&(i64::from(min) - 1).to_string(), false);
                check(&(i64::from(max) + 1).to_string(), false);
                default.to_string()
            }
            Kind::Numbers(default, values) => {
                assert!(values.contains(&default), "{name}");
                for value in values {
                    check(&value.to_string(), true);
                }
                check("1", false);
                default.to_string()
            }
            Kind::Text(default, domain) => {
                match domain {
                    Domain::Choice(values) => {
                        assert!(default.is_none_or(|s| values.contains(&s)), "{name}");
                        for value in values {
                            check(value, true);
                        }
                        check("invalid", false);
                    }
                    Domain::OrderedSubset(values) => {
                        check("", true);
                        for value in values {
                            check(value, true);
                        }
                        check(
                            &values.iter().rev().copied().collect::<Vec<_>>().join(","),
                            true,
                        );
                        check(&format!("{0},{0}", values[0]), false);
                        check("invalid", false);
                    }
                    Domain::Color => {
                        check("#112233", true);
                        check("12345", false);
                    }
                    Domain::Pages => {
                        check("home,time,shelf,calendar,quick,notifications", true);
                        check("home,time", false);
                    }
                    Domain::Connector => {
                        check("DP-1", true);
                        check("../DP-1", false);
                    }
                    Domain::Font => {
                        check(&"x".repeat(128), true);
                        check(&"x".repeat(129), false);
                    }
                    Domain::Alerts => {
                        check("none", true);
                        check("unknown", false);
                    }
                    Domain::Csv => check("one,two", true),
                }
                let Some(value) = default else { continue };
                value.to_owned()
            }
        };
        defaults.push(format!("--{name}={default}").into());
    }
    let implicit = check_reload(vec!["orbit".into()]).unwrap();
    let explicit = check_reload(defaults).unwrap();
    assert_eq!(implicit.background_rgb, explicit.background_rgb);
    assert_eq!(implicit.accent_rgb, explicit.accent_rgb);
    assert_eq!(implicit.background_opacity, explicit.background_opacity);
    assert_eq!(implicit.notch_border, explicit.notch_border);
    assert_eq!(implicit.volume_step, explicit.volume_step);
}
