use serde::Deserialize;
use std::collections::BTreeMap;
use std::ffi::OsString;
use std::fs::OpenOptions;
use std::io::{ErrorKind, Read};
use std::os::unix::fs::OpenOptionsExt;
use std::path::{Path, PathBuf};

#[cfg(test)]
mod tests;

const LIMIT: u64 = 64 * 1024;

// Names here are the native switches. TOML describes the feature itself,
// so `media_alerts = false` becomes `--no-media-alerts`, not a double negative.
const FLAGS: &str = "
    no-hide-fullscreen no-hide-games app-notifications allow-noctalia-handoff
    no-native-sound no-banner-hold no-banner-close no-app-fallback no-notification-center
    no-expanded-clock app-dnd hide-app-content reserve-space no-file-shelf no-shelf-edge
    no-shelf-add no-shelf-paste no-shelf-thumbnails persist-shelf no-calendar
    no-lunar-dates no-month-slide calendar-events no-holiday-vietnam no-holiday-international
    no-holiday-lunar no-time-tools no-timer-progress no-timer-alerts no-power-alerts
    no-fullscreen-alerts no-brightness-alerts no-brightness-control no-caps-alerts
    no-extra-locks no-keyboard-light no-layout-alerts no-fcitx-alerts no-profile-alerts
    no-media-alerts no-media-volume no-mic-level no-camera-alerts no-capture-alerts
    no-sharing-alerts no-device-alerts no-audio-alerts no-dnd-alerts no-wifi-alerts
    no-bluetooth-alerts no-headset-battery no-low-battery-alerts notch-border no-battery
    shadow touchpad-gestures no-auto-open no-resume-page no-page-transition
    no-context-open no-button-hover no-auto-sliders no-hover-preview no-scroll-volume
    no-spectrum cover-hover cover-vinyl cover-blur no-artwork no-player-switcher
    no-tab-sources no-raise-player no-shuffle-control no-repeat-control no-cover-transition
    cover-accent synced-lyrics no-player-badge auto-restart no-quick-tools no-quick-wifi
    no-quick-bluetooth no-quick-mic no-quick-dnd no-system-metrics no-metric-cpu
    no-metric-ram no-metric-gpu no-metric-cpu-temp no-metric-gpu-temp no-metric-vram
    gpu-probe webcam webcam-mirror webcam-large no-webcam-capture no-webcam-video
    webcam-mic clipboard-history no-favorites";
const NUMBERS: &str = "
    banner-seconds offset-y shelf-capacity countdown-minutes focus-minutes break-minutes
    brightness-step low-battery-threshold ui-scale corner-radius background-opacity
    collapse-delay-ms hover-delay-ms hover-growth volume-step volume-feedback-ms
    font-scale cover-scale cover-radius webcam-quality webcam-delay";
const TEXT: &str = "
    game-apps hide-exceptions game-allow fullscreen-allow monitor-mode monitor-connector
    notification-backend allow-apps block-apps page-order default-page background-color
    accent-color motion bounce font-family clock-font font-weight cover-shape favorite-apps";
const LIVE_KEYS: &str = "background-color accent-color background-opacity notch-border volume-step";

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

fn read_config(path: &Path) -> Result<String, String> {
    // A FIFO in place of the file must not block startup or the supervisor.
    let file = match OpenOptions::new()
        .read(true)
        .custom_flags(libc::O_NONBLOCK)
        .open(path)
    {
        Ok(file) => file,
        Err(e) if e.kind() == ErrorKind::NotFound => return Ok(String::new()),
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
    Ok(text)
}

fn contains(list: &str, name: &str) -> bool {
    list.split_whitespace().any(|item| item == name)
}

fn flag(name: &str) -> Option<&'static str> {
    FLAGS
        .split_whitespace()
        .find(|item| item.strip_prefix("no-").unwrap_or(item) == name)
}

type Options = BTreeMap<String, OsString>;

struct Merged {
    args: Vec<OsString>,
    restart_only: Options,
}

pub(super) struct Reload {
    args: Vec<OsString>,
    path: Option<PathBuf>,
    restart_only: Options,
}

impl Reload {
    pub(super) fn check<T>(
        &self,
        validate: impl FnOnce(Vec<OsString>) -> Result<T, String>,
    ) -> Result<T, String> {
        let candidate = merge(self.args.clone(), || load(self.path.as_deref()))?;
        // Prefer the native validation diagnostic, even if the same edit also
        // changed a restart-only setting.
        let live = validate(candidate.args)?;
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
            return Err(format!(
                "Restart Orbit to apply changes to: {}.",
                keys.join(", ")
            ));
        }
        Ok(live)
    }
}

fn load(path: Option<&Path>) -> Result<Options, String> {
    let Some(path) = path else {
        return Ok(Options::new());
    };
    read_config(path)
        .and_then(|text| parse(&text))
        .map_err(|e| format!("{}: {e}", path.display()))
}

fn parse(text: &str) -> Result<Options, String> {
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
    let mut options = Options::new();
    for (key, value) in table {
        if key.is_empty() || !key.bytes().all(|b| b.is_ascii_lowercase() || b == b'_') {
            return Err(format!(
                "invalid key {key:?}; use lowercase letters and underscores"
            ));
        }
        let name = key.replace('_', "-");
        let arg = if let Some(native) = flag(&name) {
            let enabled = value
                .as_bool()
                .ok_or_else(|| format!("{key} expects true or false"))?;
            if enabled == native.starts_with("no-") {
                continue;
            }
            format!("--{native}")
        } else if contains(NUMBERS, &name) {
            let number = value
                .as_integer()
                .and_then(|n| i32::try_from(n).ok())
                .ok_or_else(|| format!("{key} expects a 32-bit integer"))?;
            format!("--{name}={number}")
        } else if contains(TEXT, &name) {
            let value = value
                .as_str()
                .filter(|s| !s.contains('\0'))
                .ok_or_else(|| format!("{key} expects a string without NUL bytes"))?;
            format!("--{name}={value}")
        } else {
            return Err(format!("unknown setting {key:?}; see --help"));
        };
        options.insert(name, arg.into());
    }
    Ok(options)
}

// Keep values as raw Unix arguments. A value that looks like a flag must
// never enable another feature or bypass configuration validation.
fn merge(
    args: Vec<OsString>,
    load: impl FnOnce() -> Result<Options, String>,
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
            if let Some(native) = flag(key) {
                if inline {
                    return Err(format!("use --{key} or --no-{key} without a value"));
                }
                overrides.insert(
                    key.to_owned(),
                    (name == native).then(|| format!("--{native}").into()),
                );
                continue;
            }
            if contains(NUMBERS, name) || contains(TEXT, name) {
                overrides.insert(name.to_owned(), None);
                tail.push(arg);
                if !inline {
                    tail.extend(iter.next());
                }
                continue;
            }
        }
        // Removing an inverse flag must never turn `--no-webcam quit`
        // into a command. Option values have already been consumed above.
        if !bytes.starts_with(b"-") {
            return Err("run control commands without launch options".into());
        }
        tail.push(arg);
    }
    let mut options = if help { Options::new() } else { load()? };
    // Compare the effective TOML contribution, not the raw file or the
    // combined argv. Either CLI spelling of a flag masks its TOML setting.
    let restart_only = options
        .iter()
        .filter(|(key, _)| !overrides.contains_key(*key) && !contains(LIVE_KEYS, key))
        .map(|(key, arg)| (key.clone(), arg.clone()))
        .collect();
    for (key, value) in overrides {
        if let Some(arg) = value {
            options.insert(key, arg);
        } else {
            options.remove(&key);
        }
    }
    let args = std::iter::once(program)
        .chain(options.into_values())
        .chain(tail)
        .collect();
    Ok(Merged { args, restart_only })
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
