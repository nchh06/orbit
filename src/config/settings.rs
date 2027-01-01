//! One catalog for the TOML reader, CLI overrides and settings controls.
//! Defaults describe an omitted key. Never inject them into argv: the native
//! parser owns defaults and validates combinations of settings.
mod general;
mod media;
mod tools;

use Kind::*;

#[derive(Clone, Copy, Debug, Eq, PartialEq, Ord, PartialOrd)]
pub(crate) enum Group {
    General,
    Appearance,
    Motion,
    Media,
    Notifications,
    Calendar,
    Shelf,
    QuickTools,
    Advanced,
}

#[derive(Clone, Copy, Debug, Eq, PartialEq)]
pub(crate) enum Domain {
    Choice(&'static [&'static str]),
    OrderedSubset(&'static [&'static str]),
    Csv,
    Color,
    Pages,
    Alerts,
    Connector,
    Font,
}

#[derive(Clone, Copy, Debug, Eq, PartialEq)]
pub(crate) enum Kind {
    // The native flag toggles its feature away from the default.
    Bool,
    Range(i32, i32, i32), // default, inclusive minimum and maximum
    Numbers(i32, &'static [i32]),
    Text(Option<&'static str>, Domain), // None means unset, not an empty string
}

#[derive(Debug, Eq, PartialEq)]
pub(crate) struct Setting {
    pub group: Group,
    pub native: &'static str,
    pub kind: Kind,
    // Related TOML keys, not a blanket requirement that all be true.
    pub depends_on: &'static [&'static str],
    // English, Vietnamese.
    pub label: [&'static str; 2],
    pub description: [&'static str; 2],
}

const fn setting(
    group: Group,
    native: &'static str,
    kind: Kind,
    depends_on: &'static [&'static str],
    label: [&'static str; 2],
    description: [&'static str; 2],
) -> Setting {
    Setting {
        group,
        native,
        kind,
        depends_on,
        label,
        description,
    }
}

impl Setting {
    pub fn name(&self) -> &'static str {
        self.native.strip_prefix("no-").unwrap_or(self.native)
    }

    pub fn default_enabled(&self) -> Option<bool> {
        (self.kind == Bool).then(|| self.native.starts_with("no-"))
    }
}

pub(crate) fn all() -> impl Iterator<Item = &'static Setting> {
    general::ITEMS
        .iter()
        .chain(media::ITEMS)
        .chain(tools::ITEMS)
}

pub(super) fn find(name: &str) -> Option<&'static Setting> {
    all().find(|s| s.name() == name)
}

pub(crate) fn is_live(name: &str) -> bool {
    matches!(
        name,
        "reserve-space"
            | "compact-hold-seconds"
            | "compact-remember-pin"
            | "compact-performance-style"
            | "compact-performance-metrics"
            | "compact-performance-cpu-color"
            | "compact-performance-ram-color"
            | "compact-performance-cpu-temp-color"
            | "compact-performance-gpu-color"
            | "offset-y"
            | "resume-page"
            | "page-order"
            | "default-page"
            | "expanded-clock"
            | "notch-border"
            | "battery"
            | "shadow"
            | "ui-scale"
            | "corner-radius"
            | "background-opacity"
            | "font-scale"
            | "background-color"
            | "accent-color"
            | "font-family"
            | "clock-font"
            | "font-weight"
            | "motion"
            | "auto-open"
            | "hover-delay-ms"
            | "hover-preview"
            | "hover-growth"
            | "bounce"
            | "collapse-delay-ms"
            | "page-transition"
            | "context-open"
            | "button-hover"
            | "auto-sliders"
            | "scroll-volume"
            | "media-alerts"
            | "volume-step"
            | "volume-feedback-ms"
            | "spectrum"
            | "cover-scale"
            | "cover-shape"
            | "cover-radius"
            | "cover-hover"
            | "cover-vinyl"
            | "cover-blur"
            | "cover-transition"
            | "cover-accent"
            | "shuffle-control"
            | "repeat-control"
            | "player-badge"
            | "banner-hold"
            | "banner-close"
            | "power-alerts"
            | "device-alerts"
            | "audio-alerts"
            | "dnd-alerts"
            | "low-battery-alerts"
            | "low-battery-threshold"
            | "lunar-dates"
            | "month-slide"
            | "timer-progress"
            | "timer-alerts"
            | "shelf-edge"
            | "shelf-add"
            | "shelf-paste"
            | "mic-level"
            | "brightness-step"
            | "native-sound"
            | "banner-seconds"
            | "app-dnd"
            | "fullscreen-alerts"
            | "game-allow"
            | "fullscreen-allow"
            | "quick-dnd"
            | "favorites"
            | "favorite-apps"
            | "monitor-mode"
            | "monitor-connector"
            | "touchpad-gestures"
            | "time-tools"
            | "countdown-minutes"
            | "focus-minutes"
            | "break-minutes"
            | "shelf-capacity"
            | "webcam"
            | "webcam-mirror"
            | "webcam-large"
            | "webcam-capture"
            | "webcam-video"
            | "webcam-mic"
            | "webcam-quality"
            | "webcam-delay"
            | "app-fallback"
            | "notification-center"
            | "hide-app-content"
            | "allow-apps"
            | "block-apps"
            | "brightness-alerts"
            | "caps-alerts"
            | "extra-locks"
            | "keyboard-light"
            | "layout-alerts"
            | "fcitx-alerts"
            | "profile-alerts"
            | "camera-alerts"
            | "capture-alerts"
            | "sharing-alerts"
            | "wifi-alerts"
            | "bluetooth-alerts"
            | "headset-battery"
            | "hide-fullscreen"
            | "hide-games"
            | "game-apps"
            | "hide-exceptions"
            | "quick-wifi"
            | "quick-bluetooth"
            | "quick-mic"
            | "system-metrics"
            | "metric-cpu"
            | "metric-ram"
            | "metric-cpu-temp"
            | "metric-gpu"
            | "metric-gpu-temp"
            | "metric-vram"
            | "gpu-probe"
            | "quick-tools"
            | "brightness-control"
            | "clipboard-history"
            | "shelf-thumbnails"
            | "media-volume"
            | "artwork"
            | "player-switcher"
            | "tab-sources"
            | "raise-player"
            | "synced-lyrics"
            | "calendar"
            | "calendar-events"
            | "holiday-vietnam"
            | "holiday-international"
            | "holiday-lunar"
    )
}
