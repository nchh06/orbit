use std::ffi::{OsString, c_char, c_int};
use std::os::unix::ffi::OsStringExt;
use std::process::ExitCode;
use std::ptr;

#[cfg(test)]
mod tests;

unsafe extern "C" {
    fn orbit_run(argc: c_int, argv: *mut *mut c_char) -> c_int;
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

pub(super) fn run(args: Vec<OsString>) -> ExitCode {
    let status = with_argv(args.into_iter(), |argc, argv| {
        // SAFETY: main calls this once on the initial thread. Both the mutable
        // NUL-terminated strings and the null-terminated table live until the
        // C event loop returns. C neither frees them nor retains them on return.
        unsafe { orbit_run(argc, argv) }
    });
    match status {
        Some(code) => ExitCode::from(code as u8),
        None => {
            eprintln!("Invalid process arguments");
            ExitCode::from(2)
        }
    }
}
