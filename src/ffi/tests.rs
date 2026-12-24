use super::*;
use std::ffi::{CStr, c_void};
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
