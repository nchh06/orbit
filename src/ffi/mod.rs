use crate::config::{Reload, ReloadError};
use std::ffi::{CStr, OsString, c_char, c_int, c_void};
use std::os::unix::ffi::OsStringExt;
use std::process::ExitCode;
use std::ptr;

#[cfg(test)]
mod tests;

#[repr(C)]
#[derive(Default)]
pub(crate) struct OrbitLiveOptions {
    background_rgb: u32,
    accent_rgb: u32,
    background_opacity: c_int,
    notch_border: c_int,
    cover_accent: c_int,
    volume_step: c_int,
    overridden: c_int,
    native: *mut c_void,
}

type OrbitReload = unsafe extern "C" fn(
    *mut c_void,
    *const c_char,
    *mut OrbitLiveOptions,
    *mut c_char,
    usize,
) -> c_int;

// Lowercase SHA-256 hex plus NUL, matching ORBIT_FINGERPRINT_SIZE.
pub(crate) type SnapshotFingerprint = [u8; 65];

unsafe extern "C" {
    fn orbit_snapshot_fingerprint(bytes: *const u8, len: usize, out: *mut u8);
    fn orbit_run_with_reload(
        argc: c_int,
        argv: *mut *mut c_char,
        reload: Option<OrbitReload>,
        ctx: *mut c_void,
    ) -> c_int;
    fn orbit_check_reload(
        argc: c_int,
        argv: *mut *mut c_char,
        options: *mut OrbitLiveOptions,
        error: *mut c_char,
        cap: usize,
    ) -> c_int;
}

pub(crate) fn snapshot_fingerprint(bytes: &[u8]) -> SnapshotFingerprint {
    let mut out = [0; 65];
    // SAFETY: the GLib wrapper reads len bytes and writes 65 bytes.
    unsafe { orbit_snapshot_fingerprint(bytes.as_ptr(), bytes.len(), out.as_mut_ptr()) };
    out
}

// Keep the allocation owners separate: GLib compacts argv in place as it
// consumes options. Unix arguments are bytes, not necessarily UTF-8.
fn with_argv(
    args: impl Iterator<Item = OsString>,
    call: impl FnOnce(c_int, *mut *mut c_char) -> c_int,
) -> Option<c_int> {
    let mut storage = Vec::new();
    for arg in args {
        let mut bytes = arg.into_vec();
        if bytes.contains(&0) {
            return None;
        }
        bytes.push(0);
        storage.push(bytes);
    }
    if storage.is_empty() {
        return None;
    }
    let argc = c_int::try_from(storage.len()).ok()?;
    let mut argv: Vec<*mut c_char> = storage.iter_mut().map(|s| s.as_mut_ptr().cast()).collect();
    argv.push(ptr::null_mut());
    Some(call(argc, argv.as_mut_ptr()))
}

pub(crate) fn check_reload(args: Vec<OsString>) -> Result<OrbitLiveOptions, String> {
    validate_reload(args, ptr::null_mut())
}

fn validate_reload(args: Vec<OsString>, native: *mut c_void) -> Result<OrbitLiveOptions, String> {
    let mut options = OrbitLiveOptions {
        native,
        ..Default::default()
    };
    let mut error = [0_u8; 2048];
    let status = with_argv(args.into_iter(), |argc, argv| {
        // SAFETY: the C validator borrows argv and these writable outputs
        // only for this call.
        unsafe {
            orbit_check_reload(
                argc,
                argv,
                &mut options,
                error.as_mut_ptr().cast(),
                error.len(),
            )
        }
    })
    .ok_or("Invalid process arguments")?;
    if status == 0 {
        return Ok(options);
    }
    let len = error
        .iter()
        .position(|&byte| byte == 0)
        .unwrap_or(error.len());
    Err(String::from_utf8_lossy(&error[..len]).into_owned())
}

// The caller lends cap writable bytes when error is non-null.
unsafe fn write_error(error: *mut c_char, cap: usize, message: &str) {
    if error.is_null() || cap == 0 {
        return;
    }
    let mut len = message.len().min(cap - 1);
    while !message.is_char_boundary(len) {
        len -= 1;
    }
    // SAFETY: message does not overlap the output and len leaves room for NUL.
    unsafe {
        ptr::copy_nonoverlapping(message.as_ptr(), error.cast(), len);
        *error.add(len) = 0;
    }
}

pub(super) unsafe extern "C" fn reload_callback(
    ctx: *mut c_void,
    fingerprint: *const c_char,
    options: *mut OrbitLiveOptions,
    error: *mut c_char,
    cap: usize,
) -> c_int {
    // Match OrbitReload's status in orbit_control.h.
    const RESTART: c_int = 2;
    const SNAPSHOT_MISMATCH: c_int = 3;
    let report = |message: &str, status| {
        // SAFETY: this buffer is borrowed from C for this callback only.
        unsafe { write_error(error, cap, message) };
        status
    };
    if ctx.is_null() || options.is_null() {
        return report("Invalid reload request", 1);
    }
    // SAFETY: run lends the reload state to C until its event loop returns.
    let reload = unsafe { &*ctx.cast::<Reload>() };
    // SAFETY: C initializes the scratch pointer and owns its storage until
    // this callback returns. The caller ignores the snapshot on failure.
    let native = unsafe { (*options).native };
    // SAFETY: the caller lends the NUL-terminated digest for this call only.
    let fingerprint = (!fingerprint.is_null())
        .then(|| unsafe { CStr::from_ptr(fingerprint) }.to_bytes_with_nul());
    match std::panic::catch_unwind(|| {
        reload.check(fingerprint, |args| validate_reload(args, native))
    }) {
        Ok(Ok((mut live, overridden))) => {
            live.overridden = c_int::from(overridden);
            // SAFETY: C provides writable storage for the result and error.
            unsafe {
                options.write(live);
                write_error(error, cap, "");
            }
            0
        }
        Ok(Err(ReloadError::Invalid(message))) => report(&message, 1),
        Ok(Err(ReloadError::Restart(message))) => report(&message, RESTART),
        Ok(Err(ReloadError::SnapshotMismatch)) => report(
            "The configuration file no longer matches the saved snapshot.",
            SNAPSHOT_MISMATCH,
        ),
        Err(_) => report("Could not reload Orbit configuration", 1),
    }
}

pub(super) fn run(args: Vec<OsString>, reload: Option<Reload>) -> ExitCode {
    let (callback, ctx) = match reload.as_ref() {
        Some(state) => (
            Some(reload_callback as OrbitReload),
            ptr::from_ref(state).cast_mut().cast(),
        ),
        None => (None, ptr::null_mut()),
    };
    let status = with_argv(args.into_iter(), |argc, argv| {
        // SAFETY: main calls this once on the initial thread. Both the mutable
        // NUL-terminated strings and the null-terminated table live until the
        // C event loop returns, as does the callback state. C neither frees
        // these allocations nor retains them on return.
        unsafe { orbit_run_with_reload(argc, argv, callback, ctx) }
    });
    match status {
        Some(code) => ExitCode::from(code as u8),
        None => {
            eprintln!("Invalid process arguments");
            ExitCode::from(2)
        }
    }
}
