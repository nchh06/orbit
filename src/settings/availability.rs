//! Editing prerequisites, rather than the catalog's broader related-key list.
use super::{Control, Domain, Kind, Window};
use std::ffi::CStr;

type Reason = [&'static CStr; 2];

const DYNAMIC: Reason = [c"Choose Dynamic motion.", c"Chọn chuyển động Linh hoạt."];
const MOTION: Reason = [c"Turn on motion.", c"Bật chuyển động."];
const AUTO_OPEN: Reason = [c"Turn on Open on hover.", c"Bật Mở khi rê chuột."];
const HOVER_PREVIEW: Reason = [c"Turn on Widen on hover.", c"Bật Nới rộng khi rê chuột."];
const ARTWORK: Reason = [c"Turn on cover art.", c"Bật ảnh bìa."];
const VINYL: Reason = [
    c"Turn off vinyl-style cover.",
    c"Tắt ảnh bìa kiểu đĩa than.",
];
const ROUNDED: Reason = [c"Choose the Rounded cover shape.", c"Chọn ảnh bìa bo góc."];
const ACCENT: Reason = [c"Clear the custom accent color.", c"Bỏ màu nhấn tùy chỉnh."];
const APP_NOTICES: Reason = [c"Turn on app notifications.", c"Bật thông báo ứng dụng."];
const NATIVE: Reason = [
    c"Choose Receive directly for app notifications.",
    c"Chọn Nhận trực tiếp cho thông báo ứng dụng.",
];
const AUDIO: Reason = [
    c"Turn on system volume and mute alerts.",
    c"Bật thông báo âm lượng và tắt tiếng.",
];
const SCROLL_VOLUME: Reason = [
    c"Turn on Scroll to change volume.",
    c"Bật Cuộn để chỉnh âm lượng.",
];
const CALENDAR: Reason = [c"Turn on the calendar.", c"Bật lịch."];
const TIMERS: Reason = [c"Turn on timers.", c"Bật công cụ hẹn giờ."];
const SHELF: Reason = [c"Turn on the file shelf.", c"Bật khay tệp."];
const RESERVE: Reason = [
    c"Turn on Reserve screen space.",
    c"Bật Chừa chỗ trên màn hình.",
];
const QUICK: Reason = [c"Turn on Quick Tools.", c"Bật Tiện ích nhanh."];
const DND: Reason = [
    c"Turn on the Do Not Disturb switch.",
    c"Bật công tắc Không làm phiền.",
];
const METRICS: Reason = [c"Turn on System gauges.", c"Bật Chỉ số hệ thống."];
const GPU: Reason = [c"Turn on Read GPU metrics.", c"Bật Đọc chỉ số GPU."];
const CAMERA: Reason = [c"Turn on the webcam.", c"Bật webcam."];
const VIDEO: Reason = [c"Turn on video recording.", c"Bật quay video."];
const SHUTTER: Reason = [
    c"Turn on photos or video recording.",
    c"Bật chụp ảnh hoặc quay video.",
];
const FAVORITES: Reason = [
    c"Turn on favorite app shortcuts.",
    c"Bật lối tắt ứng dụng yêu thích.",
];
const BRIGHTNESS: Reason = [
    c"Turn on display brightness control.",
    c"Bật điều chỉnh độ sáng màn hình.",
];
const GAMES: Reason = [c"Turn on Hide during games.", c"Bật Ẩn khi chơi game."];
const FULLSCREEN: Reason = [c"Turn on Hide in fullscreen.", c"Bật Ẩn khi toàn màn hình."];
const FULLSCREEN_ALERTS: Reason = [
    c"Turn on alerts over fullscreen windows.",
    c"Bật thông báo trên cửa sổ toàn màn hình.",
];

// Match the native checks only for values that can be temporarily invalid in
// the draft *and* have an editing prerequisite. Save still owns validation.
fn needs_correction(control: &Control) -> bool {
    if !control.explicit {
        return false;
    }
    let value = control.value.to_str().expect("UTF-8 control value");
    match control.item.kind {
        Kind::Range(_, min, max) => !value.parse().is_ok_and(|n| (min..=max).contains(&n)),
        Kind::Numbers(_, options) => !value.parse().is_ok_and(|n| options.contains(&n)),
        Kind::Text(_, Domain::Choice(options)) => !options.contains(&value),
        Kind::Text(_, Domain::Connector) => {
            !value.starts_with(|c: char| c.is_ascii_alphanumeric())
                || !value
                    .bytes()
                    .all(|b| b.is_ascii_alphanumeric() || b"_.-".contains(&b))
        }
        Kind::Text(_, Domain::Alerts) => {
            value != "none"
                && !value.split(',').all(|part| {
                    matches!(
                        part,
                        "battery" | "privacy" | "timer" | "audio" | "media" | "system" | "apps"
                    )
                })
        }
        _ => false,
    }
}

impl Window {
    fn value(&self, key: &str) -> &CStr {
        &self
            .controls
            .iter()
            .find(|control| control.key() == key)
            .expect("availability rule references a catalog control")
            .value
    }

    pub(super) fn reason(&self, control: &Control, lang: usize) -> &'static CStr {
        // Read resolved values, including inherited defaults. These checks
        // do not depend on other rows' reason strings or mutate the draft.
        let enabled = |key| self.value(key) == c"true";
        let motion = || self.value("motion") != c"off";
        let dynamic = || self.value("motion") == c"dynamic";
        let native = || self.value("notification_backend") == c"native";
        let quick = || enabled("quick_tools");
        let metrics = || enabled("system_metrics");
        let webcam = || enabled("webcam");
        let apps = || enabled("app_notifications");
        let blocked = |requirements: &[(bool, Reason)]| {
            requirements
                .iter()
                .find(|(met, _)| !met)
                .filter(|_| !needs_correction(control))
                .map_or(c"", |(_, reason)| reason[lang])
        };
        match control.key() {
            "monitor_connector" => blocked(&[(
                self.value("monitor_mode") == c"fixed",
                [
                    c"Choose Fixed monitor mode.",
                    c"Chọn chế độ màn hình Cố định.",
                ],
            )]),
            "auto_open" | "hover_preview" | "bounce" => blocked(&[(dynamic(), DYNAMIC)]),
            "hover_delay_ms" => blocked(&[(dynamic(), DYNAMIC), (enabled("auto_open"), AUTO_OPEN)]),
            "hover_growth" => blocked(&[
                (dynamic(), DYNAMIC),
                (enabled("hover_preview"), HOVER_PREVIEW),
            ]),
            "page_transition" => blocked(&[(motion(), MOTION)]),
            "volume_step" => blocked(&[(enabled("scroll_volume"), SCROLL_VOLUME)]),
            "volume_feedback_ms" | "mic_level" => blocked(&[(enabled("audio_alerts"), AUDIO)]),
            // The shape and scale also style the placeholder when artwork is disabled.
            // Vinyl keeps the circular frame even with motion off.
            "cover_shape" => blocked(&[(!enabled("cover_vinyl"), VINYL)]),
            "cover_radius" => blocked(&[
                (!enabled("cover_vinyl"), VINYL),
                (self.value("cover_shape") == c"rounded", ROUNDED),
            ]),
            "cover_hover" | "cover_transition" => {
                blocked(&[(enabled("artwork"), ARTWORK), (motion(), MOTION)])
            }
            "cover_blur" => blocked(&[(enabled("artwork"), ARTWORK)]),
            "cover_accent" => blocked(&[
                (enabled("artwork"), ARTWORK),
                (self.value("accent_color").is_empty(), ACCENT),
            ]),
            "tab_sources" => blocked(&[(
                enabled("player_switcher") || enabled("raise_player"),
                [
                    c"Turn on the player switcher or Open player from cover.",
                    c"Bật bộ chuyển trình phát hoặc Mở trình phát từ ảnh bìa.",
                ],
            )]),
            "notification_backend" if enabled("allow_noctalia_handoff") => c"",
            "notification_backend"
            | "banner_seconds"
            | "banner_hold"
            | "banner_close"
            | "app_fallback"
            | "notification_center"
            | "app_dnd"
            | "hide_app_content"
            | "allow_apps"
            | "block_apps" => blocked(&[(apps(), APP_NOTICES)]),
            // Once opted in, always allow revoking the handoff. Changing either
            // prerequisite can otherwise strand the draft in a native validation error.
            "allow_noctalia_handoff" if control.value.as_c_str() == c"true" => c"",
            "allow_noctalia_handoff" | "native_sound" => {
                blocked(&[(apps(), APP_NOTICES), (native(), NATIVE)])
            }
            "low_battery_threshold" => blocked(&[(
                enabled("low_battery_alerts"),
                [c"Turn on low battery warnings.", c"Bật cảnh báo pin yếu."],
            )]),
            "lunar_dates"
            | "calendar_events"
            | "holiday_vietnam"
            | "holiday_international"
            | "holiday_lunar" => blocked(&[(enabled("calendar"), CALENDAR)]),
            "month_slide" => blocked(&[(enabled("calendar"), CALENDAR), (motion(), MOTION)]),
            "timer_progress" | "timer_alerts" | "countdown_minutes" | "focus_minutes"
            | "break_minutes" => blocked(&[(enabled("time_tools"), TIMERS)]),
            "shelf_edge" => blocked(&[
                (enabled("file_shelf"), SHELF),
                (enabled("reserve_space"), RESERVE),
            ]),
            "shelf_add" | "shelf_paste" | "shelf_thumbnails" | "persist_shelf"
            | "shelf_capacity" => blocked(&[(enabled("file_shelf"), SHELF)]),
            "quick_wifi" | "quick_bluetooth" | "quick_mic" | "system_metrics" | "favorites" => {
                blocked(&[(quick(), QUICK)])
            }
            "quick_dnd" => blocked(&[(quick(), QUICK), (apps(), APP_NOTICES)]),
            "dnd_alerts" => blocked(&[
                (quick(), QUICK),
                (apps(), APP_NOTICES),
                (enabled("quick_dnd"), DND),
            ]),
            "metric_cpu" | "metric_ram" | "metric_cpu_temp" => {
                blocked(&[(quick(), QUICK), (metrics(), METRICS)])
            }
            "metric_gpu" | "metric_gpu_temp" | "metric_vram" => blocked(&[
                (quick(), QUICK),
                (metrics(), METRICS),
                (enabled("gpu_probe"), GPU),
            ]),
            "webcam_mirror" | "webcam_large" | "webcam_capture" | "webcam_video" => {
                blocked(&[(quick(), QUICK), (webcam(), CAMERA)])
            }
            "webcam_mic" | "webcam_quality" => blocked(&[
                (quick(), QUICK),
                (webcam(), CAMERA),
                (enabled("webcam_video"), VIDEO),
            ]),
            "webcam_delay" => blocked(&[
                (quick(), QUICK),
                (webcam(), CAMERA),
                (
                    enabled("webcam_capture") || enabled("webcam_video"),
                    SHUTTER,
                ),
            ]),
            "favorite_apps" => blocked(&[(quick(), QUICK), (enabled("favorites"), FAVORITES)]),
            "brightness_step" => blocked(&[(enabled("brightness_control"), BRIGHTNESS)]),
            "game_apps" => blocked(&[(enabled("hide_games"), GAMES)]),
            "hide_exceptions" => blocked(&[(
                enabled("hide_games") || enabled("hide_fullscreen"),
                [
                    c"Turn on hiding during games or in fullscreen.",
                    c"Bật ẩn khi chơi game hoặc khi toàn màn hình.",
                ],
            )]),
            "game_allow" => blocked(&[
                (enabled("hide_games"), GAMES),
                (enabled("fullscreen_alerts"), FULLSCREEN_ALERTS),
            ]),
            "fullscreen_allow" => blocked(&[
                (enabled("hide_fullscreen"), FULLSCREEN),
                (enabled("fullscreen_alerts"), FULLSCREEN_ALERTS),
            ]),
            // Keep independent controls, including the opt-ins for webcam,
            // clipboard history and GPU probing, editable on their own.
            _ => c"",
        }
    }
}
