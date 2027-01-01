//! Synchronous bridge between GTK controls and the Rust-owned settings draft.
use crate::config::settings::{self, Domain, Kind, Setting};
use crate::config::storage::{Draft, Error};
use std::ffi::{CStr, CString, c_char, c_int, c_void};
use std::panic::{AssertUnwindSafe, catch_unwind};
use std::process::ExitCode;
use toml_edit::Value;

mod availability;
#[cfg(test)]
mod tests;

unsafe extern "C" {
    fn orbit_settings_run(ctx: *mut c_void) -> c_int;
}

// Keep field order and operation numbers in sync with orbit_settings.h.
#[repr(C)]
struct Row {
    key: *const c_char,
    label: *const c_char,
    description: *const c_char,
    value: *const c_char,
    choices: *const c_char,
    group: c_int,
    kind: c_int,
    min: c_int,
    max: c_int,
    live: c_int,
    explicit_value: c_int,
    saved_value: *const c_char,
    saved_explicit: c_int,
    changed: c_int,
}

struct Control {
    item: &'static Setting,
    key: CString,
    label: [CString; 2],
    description: [CString; 2],
    choices: CString,
    value: CString,
    explicit: bool,
    // Only edited rows need a second display value.
    before: Option<(CString, bool)>,
}

fn string(text: &str) -> CString {
    CString::new(text).expect("catalog and validated values contain no NUL bytes")
}

impl Control {
    fn new(item: &'static Setting) -> Self {
        let choices = match item.kind {
            Kind::Text(_, Domain::Choice(list) | Domain::OrderedSubset(list)) => list.join(","),
            Kind::Numbers(_, list) => list
                .iter()
                .map(i32::to_string)
                .collect::<Vec<_>>()
                .join(","),
            _ => String::new(),
        };
        Self {
            item,
            key: string(&item.name().replace('-', "_")),
            label: item.label.map(string),
            description: item.description.map(string),
            choices: string(&choices),
            value: CString::default(),
            explicit: false,
            before: None,
        }
    }

    fn key(&self) -> &str {
        self.key.to_str().expect("ASCII catalog key")
    }

    fn refresh(&mut self, draft: Option<&Draft>) {
        let value = draft.and_then(|d| d.get(self.key()));
        self.explicit = value.is_some();
        self.value = self.display_value(value);
        self.before = draft.filter(|d| d.changed(self.key())).map(|d| {
            let original = d.original(self.key());
            (self.display_value(original), original.is_some())
        });
    }

    fn display_value(&self, value: Option<&Value>) -> CString {
        match self.item.kind {
            Kind::Bool => {
                let enabled = value
                    .and_then(Value::as_bool)
                    .or_else(|| self.item.default_enabled());
                string(if enabled == Some(true) {
                    "true"
                } else {
                    "false"
                })
            }
            Kind::Range(default, ..) | Kind::Numbers(default, _) => {
                let n = value
                    .and_then(Value::as_integer)
                    .unwrap_or(i64::from(default));
                string(&n.to_string())
            }
            Kind::Text(default, _) => string(
                value
                    .and_then(Value::as_str)
                    .or(default)
                    .unwrap_or_default(),
            ),
        }
    }

    fn row(&self, lang: usize) -> Row {
        let (saved_value, saved_explicit) = self
            .before
            .as_ref()
            .map_or((self.value.as_ptr(), self.explicit), |(text, explicit)| {
                (text.as_ptr(), *explicit)
            });
        let (kind, min, max) = match self.item.kind {
            Kind::Bool => (0, 0, 0),
            Kind::Range(_, min, max) => (1, min, max),
            Kind::Numbers(..) | Kind::Text(_, Domain::Choice(_)) => (2, 0, 0),
            Kind::Text(..) => (3, 0, 0),
        };
        Row {
            key: self.key.as_ptr(),
            label: self.label[lang].as_ptr(),
            description: self.description[lang].as_ptr(),
            value: self.value.as_ptr(),
            choices: self.choices.as_ptr(),
            group: self.item.group as c_int,
            kind,
            min,
            max,
            live: settings::is_live(self.item.name()).into(),
            explicit_value: self.explicit.into(),
            saved_value,
            saved_explicit: saved_explicit.into(),
            changed: self.before.is_some().into(),
        }
    }

    fn parse(&self, text: &str) -> Result<Value, Error> {
        let invalid = || Error::Invalid(format!("Invalid value for {}", self.key()));
        match self.item.kind {
            Kind::Bool => text.parse::<bool>().map(Value::from).map_err(|_| invalid()),
            Kind::Range(..) | Kind::Numbers(..) => {
                text.parse::<i64>().map(Value::from).map_err(|_| invalid())
            }
            Kind::Text(..) => Ok(text.into()),
        }
    }
}

const SET: c_int = 0;
const RESET: c_int = 1;
const RESET_GROUP: c_int = 2;
const RESET_ALL: c_int = 3;
const DISCARD: c_int = 4;
const SAVE: c_int = 5;
const RELOAD: c_int = 6;

struct Window {
    draft: Option<Draft>,
    controls: Vec<Control>,
    error: [CString; 2],
    problem: c_int,
}

fn open() -> Result<Draft, Error> {
    Draft::open_user(
        std::env::var_os("XDG_CONFIG_HOME"),
        std::env::var_os("HOME"),
    )
}

impl Window {
    fn new(source: Result<Draft, Error>) -> Self {
        let mut window = Self {
            draft: None,
            controls: settings::all().map(Control::new).collect(),
            error: Default::default(),
            problem: 0,
        };
        match source {
            Ok(draft) => window.draft = Some(draft),
            Err(error) => window.report(error),
        }
        window.refresh();
        window
    }

    fn refresh(&mut self) {
        for control in &mut self.controls {
            control.refresh(self.draft.as_ref());
        }
    }

    fn report(&mut self, error: Error) {
        self.problem = match &error {
            Error::Conflict => 1,
            Error::Committed(_) => 2,
            _ => 0,
        };
        let en = error.to_string();
        let vi = match error {
            Error::Conflict => {
                "Tệp đã thay đổi hoặc đang được ghi. Hãy kiểm tra rồi tải lại.".into()
            }
            Error::TooLarge => "Tệp cài đặt vượt quá 64 KiB.".into(),
            Error::Io(_) => {
                "Không thể truy cập tệp cài đặt. Hãy kiểm tra quyền và dung lượng đĩa.".into()
            }
            Error::Committed(_) => {
                "Đã lưu nhưng không thể đồng bộ thư mục. Hãy kiểm tra lại tệp.".into()
            }
            Error::Invalid(_) => {
                if let Some((_, line)) = en.rsplit_once("near line ") {
                    format!("Cấu hình không hợp lệ gần dòng {line}. Hãy sửa tệp rồi tải lại.")
                } else if let Some(control) = self
                    .controls
                    .iter()
                    .find(|c| en.contains(c.item.native) || en.contains(c.key()))
                {
                    format!(
                        "Kiểm tra giá trị và các tùy chọn liên quan đến «{}».",
                        control.item.label[1]
                    )
                } else {
                    "Cấu hình không hợp lệ. Hãy kiểm tra config.toml và thử lại.".into()
                }
            }
        };
        self.error = [string(en.trim()), string(&vi)];
    }

    fn apply(&mut self, op: c_int, index: c_int, value: Option<&str>) -> Result<(), Error> {
        let invalid = || Error::Invalid("Invalid settings action".into());
        if op == RELOAD {
            if let Some(draft) = self.draft.as_mut() {
                draft.reload()?;
            } else {
                self.draft = Some(open()?);
            }
        } else {
            let draft = self.draft.as_mut().ok_or_else(invalid)?;
            match op {
                SET | RESET => {
                    let control = self.controls.get_mut(index as usize).ok_or_else(invalid)?;
                    if op == SET {
                        draft.set(control.key(), control.parse(value.ok_or_else(invalid)?)?)?;
                    } else {
                        draft.reset(control.key())?;
                    }
                    control.refresh(Some(draft));
                    return Ok(());
                }
                RESET_GROUP => {
                    let group = settings::all()
                        .map(|s| s.group)
                        .find(|g| *g as c_int == index)
                        .ok_or_else(invalid)?;
                    draft.reset_group(group);
                }
                RESET_ALL => draft.reset_all(),
                DISCARD => draft.discard(),
                SAVE => {
                    let result = draft.save();
                    self.refresh();
                    return result;
                }
                _ => return Err(invalid()),
            }
        }
        self.refresh();
        Ok(())
    }
}

// GTK never retains a Rust borrow. No callback invokes GTK, and no unwind may
// cross the C boundary, including on a stale index or malformed input.
fn callback<T: Copy>(ctx: *mut c_void, fallback: T, f: impl FnOnce(&mut Window) -> T) -> T {
    if ctx.is_null() {
        return fallback;
    }
    // SAFETY: run lends GTK this pointer until the application loop returns.
    catch_unwind(AssertUnwindSafe(|| {
        f(unsafe { &mut *ctx.cast::<Window>() })
    }))
    .unwrap_or(fallback)
}

#[unsafe(no_mangle)]
extern "C" fn orbit_settings_count(ctx: *mut c_void) -> c_int {
    callback(ctx, 0, |w| w.controls.len() as c_int)
}

#[unsafe(no_mangle)]
extern "C" fn orbit_settings_dirty(ctx: *mut c_void) -> c_int {
    callback(ctx, 0, |w| {
        w.draft.as_ref().is_some_and(Draft::is_dirty).into()
    })
}

#[unsafe(no_mangle)]
extern "C" fn orbit_settings_review_valid(ctx: *mut c_void) -> c_int {
    callback(ctx, 0, |w| {
        w.draft.as_ref().is_some_and(Draft::review_valid).into()
    })
}

#[unsafe(no_mangle)]
extern "C" fn orbit_settings_can_retry(ctx: *mut c_void) -> c_int {
    callback(ctx, 0, |w| {
        w.draft.as_ref().is_some_and(Draft::can_retry).into()
    })
}

#[unsafe(no_mangle)]
extern "C" fn orbit_settings_saved_fingerprint(ctx: *mut c_void, out: *mut c_char) -> c_int {
    callback(ctx, 0, |w| {
        let Some(fingerprint) = w.draft.as_ref().and_then(Draft::saved_fingerprint) else {
            return 0;
        };
        if out.is_null() {
            return 0;
        }
        // SAFETY: C supplies a writable ORBIT_FINGERPRINT_SIZE byte buffer.
        unsafe {
            out.cast::<crate::ffi::SnapshotFingerprint>()
                .write(fingerprint)
        };
        1
    })
}

#[unsafe(no_mangle)]
extern "C" fn orbit_settings_writable(ctx: *mut c_void) -> c_int {
    callback(ctx, 0, |w| w.draft.is_some().into())
}

#[unsafe(no_mangle)]
extern "C" fn orbit_settings_error(ctx: *mut c_void, vi: c_int) -> *const c_char {
    callback(ctx, c"Settings unavailable".as_ptr(), |w| {
        w.error[usize::from(vi != 0)].as_ptr()
    })
}

#[unsafe(no_mangle)]
extern "C" fn orbit_settings_reason(ctx: *mut c_void, index: c_int, vi: c_int) -> *const c_char {
    callback(ctx, c"".as_ptr(), |w| {
        w.controls
            .get(index as usize)
            .map_or(c"", |control| w.reason(control, usize::from(vi != 0)))
            .as_ptr()
    })
}

#[unsafe(no_mangle)]
extern "C" fn orbit_settings_row(
    ctx: *mut c_void,
    index: c_int,
    vi: c_int,
    out: *mut Row,
) -> c_int {
    callback(ctx, 0, |w| {
        let Some(control) = w.controls.get(index as usize) else {
            return 0;
        };
        if out.is_null() {
            return 0;
        }
        // SAFETY: C supplies one writable OrbitSettingRow for this call.
        unsafe { out.write(control.row(usize::from(vi != 0))) };
        1
    })
}

#[unsafe(no_mangle)]
extern "C" fn orbit_settings_problem(ctx: *mut c_void) -> c_int {
    callback(ctx, 0, |w| w.problem)
}

#[unsafe(no_mangle)]
extern "C" fn orbit_settings_action(
    ctx: *mut c_void,
    action: c_int,
    index: c_int,
    value: *const c_char,
) -> c_int {
    callback(ctx, 0, |w| {
        let value = if action == SET && !value.is_null() {
            // SAFETY: the caller provides a NUL-terminated string for SET.
            unsafe { CStr::from_ptr(value) }.to_str().ok()
        } else {
            None
        };
        match w.apply(action, index, value) {
            Ok(()) => {
                w.error = Default::default();
                w.problem = 0;
                1
            }
            Err(e) => {
                w.report(e);
                0
            }
        }
    })
}

pub fn run() -> ExitCode {
    let mut window = Window::new(open());
    // SAFETY: the C application and all callbacks finish before window drops.
    let status = unsafe { orbit_settings_run((&raw mut window).cast()) };
    ExitCode::from(u8::try_from(status).unwrap_or(1))
}
