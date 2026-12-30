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
    )
}
