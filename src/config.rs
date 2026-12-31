use serde::Deserialize;
use std::collections::BTreeMap;
use std::ffi::OsString;
use std::fs::OpenOptions;
use std::io::{ErrorKind, Read};
use std::os::unix::fs::OpenOptionsExt;
use std::path::{Path, PathBuf};

pub(crate) mod settings;
pub(crate) mod storage;
use settings::Kind;
#[cfg(test)]
mod tests;

const LIMIT: u64 = 64 * 1024;

fn config_path(xdg: Option<OsString>, home: Option<OsString>) -> Option<PathBuf> {
    xdg.map(PathBuf::from)
        .filter(|p| p.is_absolute())
        .or_else(|| {
            home.map(PathBuf::from)
                .filter(|p| p.is_absolute())
                .map(|p| p.join(".config"))
        })
        .map(|p| p.join("orbit/config.toml"))
}

fn read_config(path: &Path) -> Result<Option<String>, String> {
    // A FIFO in place of the file must not block startup or the supervisor.
    let file = match OpenOptions::new()
        .read(true)
        .custom_flags(libc::O_NONBLOCK)
        .open(path)
    {
        Ok(file) => file,
        Err(e) if e.kind() == ErrorKind::NotFound => return Ok(None),
        Err(e) => return Err(e.to_string()),
    };
    let meta = file.metadata().map_err(|e| e.to_string())?;
    if !meta.is_file() {
        return Err("expected a regular file".into());
    }
    let mut text = String::new();
    file.take(LIMIT + 1)
        .read_to_string(&mut text)
        .map_err(|e| e.to_string())?;
    if text.len() as u64 > LIMIT {
        return Err("configuration exceeds 64 KiB".into());
    }
    Ok(Some(text))
}

type Options = BTreeMap<String, OsString>;
type ExplicitOptions = BTreeMap<String, Option<OsString>>;

struct Merged {
    args: Vec<OsString>,
    restart_only: Options,
    overridden: bool,
}

pub(super) struct Reload {
    args: Vec<OsString>,
    path: Option<PathBuf>,
    restart_only: Options,
}

#[derive(Debug, PartialEq, Eq)]
pub(super) enum ReloadError {
    Invalid(String),
    Restart(String),
    SnapshotMismatch,
}

impl Reload {
    pub(super) fn check<T>(
        &self,
        fingerprint: Option<&[u8]>,
        validate: impl FnOnce(Vec<OsString>) -> Result<T, String>,
    ) -> Result<(T, bool), ReloadError> {
        let path = self.path.as_deref();
        let snapshot = fingerprint
            .map(|expected| read_snapshot(path, expected))
            .transpose()?;
        let candidate = merge(self.args.clone(), || match snapshot {
            // Parse exactly the buffer that passed the fingerprint check.
            Some((path, text)) => {
                parse_explicit(&text).map_err(|e| format!("{}: {e}", path.display()))
            }
            None => load(path),
        })
        .map_err(ReloadError::Invalid)?;
        // Prefer the native validation diagnostic, even if the same edit also
        // changed a restart-only setting.
        let live = validate(candidate.args).map_err(ReloadError::Invalid)?;
        let mut changed: Vec<_> = self
            .restart_only
            .keys()
            .chain(candidate.restart_only.keys())
            .filter(|key| self.restart_only.get(*key) != candidate.restart_only.get(*key))
            .collect();
        changed.sort_unstable();
        changed.dedup();
        if !changed.is_empty() {
            let keys: Vec<_> = changed.iter().map(|key| key.replace('-', "_")).collect();
            return Err(ReloadError::Restart(format!(
                "Restart Orbit to apply changes to: {}.",
                keys.join(", ")
            )));
        }
        Ok((live, candidate.overridden))
    }
}

fn read_snapshot<'a>(
    path: Option<&'a Path>,
    expected: &[u8],
) -> Result<(&'a Path, String), ReloadError> {
    let path = path.ok_or(ReloadError::SnapshotMismatch)?;
    let text = read_config(path)
        .ok()
        .flatten()
        .ok_or(ReloadError::SnapshotMismatch)?;
    if crate::ffi::snapshot_fingerprint(text.as_bytes()) != expected {
        return Err(ReloadError::SnapshotMismatch);
    }
    Ok((path, text))
}

fn load(path: Option<&Path>) -> Result<ExplicitOptions, String> {
    let Some(path) = path else {
        return Ok(ExplicitOptions::new());
    };
    read_config(path)
        .and_then(|text| parse_explicit(text.as_deref().unwrap_or_default()))
        .map_err(|e| format!("{}: {e}", path.display()))
}

fn parse(text: &str) -> Result<Options, String> {
    Ok(parse_explicit(text)?
        .into_iter()
        .filter_map(|(key, arg)| arg.map(|arg| (key, arg)))
        .collect())
}

fn parse_explicit(text: &str) -> Result<ExplicitOptions, String> {
    // Never echo the source line into the service journal.
    let location = |e: toml::de::Error| {
        let offset = e.span().map_or(0, |span| span.start);
        let line = text.as_bytes()[..offset.min(text.len())]
            .iter()
            .filter(|&&b| b == b'\n')
            .count()
            + 1;
        format!("invalid TOML near line {line}")
    };
    let de = toml::Deserializer::parse(text).map_err(location)?;
    let table = BTreeMap::<String, toml::Value>::deserialize(de).map_err(location)?;
    let mut options = ExplicitOptions::new();
    for (key, value) in table {
        if key.is_empty() || !key.bytes().all(|b| b.is_ascii_lowercase() || b == b'_') {
            return Err(format!(
                "invalid key {key:?}; use lowercase letters and underscores"
            ));
        }
        let name = key.replace('_', "-");
        let setting =
            settings::find(&name).ok_or_else(|| format!("unknown setting {key:?}; see --help"))?;
        let arg = match setting.kind {
            Kind::Bool => {
                let native = setting.native;
                let enabled = value
                    .as_bool()
                    .ok_or_else(|| format!("{key} expects true or false"))?;
                if Some(enabled) == setting.default_enabled() {
                    // The default needs no native argument but is still an
                    // explicit TOML key that a launch flag can mask.
                    options.insert(name, None);
                    continue;
                }
                format!("--{native}")
            }
            Kind::Range(..) | Kind::Numbers(..) => {
                let number = value
                    .as_integer()
                    .and_then(|n| i32::try_from(n).ok())
                    .ok_or_else(|| format!("{key} expects a 32-bit integer"))?;
                format!("--{name}={number}")
            }
            Kind::Text(..) => {
                let value = value
                    .as_str()
                    .filter(|s| !s.contains('\0'))
                    .ok_or_else(|| format!("{key} expects a string without NUL bytes"))?;
                format!("--{name}={value}")
            }
        };
        options.insert(name, Some(arg.into()));
    }
    Ok(options)
}

// Keep values as raw Unix arguments. A value that looks like a flag must
// never enable another feature or bypass configuration validation.
fn merge(
    args: Vec<OsString>,
    load: impl FnOnce() -> Result<ExplicitOptions, String>,
) -> Result<Merged, String> {
    let mut overrides = BTreeMap::new();
    let mut tail = Vec::new();
    let mut iter = args.into_iter();
    let program = iter.next().ok_or("missing program name")?;
    let mut help = false;
    while let Some(arg) = iter.next() {
        if arg == "--" {
            tail.push(arg);
            tail.extend(iter);
            break;
        }
        let bytes = arg.as_encoded_bytes();
        let option = bytes.split(|&b| b == b'=').next().unwrap_or_default();
        let inline = option.len() != bytes.len();
        let name = std::str::from_utf8(option).unwrap_or_default();
        if matches!(name, "--help" | "--help-all" | "-h" | "-?") && !inline {
            help = true;
        }
        if let Some(name) = name.strip_prefix("--") {
            let key = name.strip_prefix("no-").unwrap_or(name);
            if let Some(setting) = settings::find(key) {
                if setting.kind == Kind::Bool {
                    let native = setting.native;
                    if inline {
                        return Err(format!("use --{key} or --no-{key} without a value"));
                    }
                    overrides.insert(
                        key.to_owned(),
                        (name == native).then(|| format!("--{native}").into()),
                    );
                    continue;
                }
                if key == name {
                    overrides.insert(name.to_owned(), None);
                    tail.push(arg);
                    if !inline {
                        tail.extend(iter.next());
                    }
                    continue;
                }
            }
        }
        // Removing an inverse flag must never turn `--no-webcam quit`
        // into a command. Option values have already been consumed above.
        if !bytes.starts_with(b"-") {
            return Err("run control commands without launch options".into());
        }
        tail.push(arg);
    }
    let mut options = if help {
        ExplicitOptions::new()
    } else {
        load()?
    };
    let overridden = overrides.keys().any(|key| options.contains_key(key));
    // Compare the effective TOML contribution, not the raw file or the
    // combined argv. Either CLI spelling of a flag masks its TOML setting.
    let restart_only = options
        .iter()
        .filter(|(key, _)| !overrides.contains_key(*key) && !settings::is_live(key))
        .filter_map(|(key, arg)| arg.as_ref().map(|arg| (key.clone(), arg.clone())))
        .collect();
    options.extend(overrides);
    let args = std::iter::once(program)
        .chain(options.into_values().flatten())
        .chain(tail)
        .collect();
    Ok(Merged {
        args,
        restart_only,
        overridden,
    })
}

pub(super) fn arguments(args: Vec<OsString>) -> Result<(Vec<OsString>, Option<Reload>), String> {
    arguments_at(args, || {
        config_path(
            std::env::var_os("XDG_CONFIG_HOME"),
            std::env::var_os("HOME"),
        )
    })
}

fn arguments_at(
    args: Vec<OsString>,
    path: impl FnOnce() -> Option<PathBuf>,
) -> Result<(Vec<OsString>, Option<Reload>), String> {
    // A command targets the running process, even if its file now has errors.
    if args
        .get(1)
        .is_some_and(|arg| !arg.as_encoded_bytes().starts_with(b"-"))
    {
        return Ok((args, None));
    }
    let path = path();
    let initial = merge(args.clone(), || load(path.as_deref()))?;
    let reload = Reload {
        args,
        path,
        restart_only: initial.restart_only,
    };
    Ok((initial.args, Some(reload)))
}
