use super::*;
use std::fs;
use std::ptr;

#[test]
fn bridge_exposes_the_catalog_and_rejects_invalid_requests() {
    let mut window = Window::new(Err(Error::Invalid("Invalid TOML near line 2".into())));
    let ctx = (&raw mut window).cast();
    assert_eq!(orbit_settings_count(ctx), 149);
    assert_eq!(orbit_settings_writable(ctx), 0);
    assert_eq!(orbit_settings_dirty(ctx), 0);
    for lang in 0..=1 {
        // SAFETY: no action invalidates the borrowed strings during this loop.
        let error = unsafe { CStr::from_ptr(orbit_settings_error(ctx, lang)) };
        assert!(error.to_str().unwrap().contains('2'));
        for i in 0..149 {
            let mut row = std::mem::MaybeUninit::uninit();
            assert_eq!(orbit_settings_row(ctx, i, lang, row.as_mut_ptr()), 1);
            // SAFETY: the successful call initialized all fields.
            let row = unsafe { row.assume_init() };
            assert!((0..9).contains(&row.group));
            assert!((0..4).contains(&row.kind));
            for s in [row.label, row.description, row.key] {
                assert!(!unsafe { CStr::from_ptr(s) }.is_empty());
            }
        }
    }
    assert_eq!(orbit_settings_action(ctx, 5, 0, ptr::null()), 0);
    assert_eq!(orbit_settings_row(ctx, -1, 0, ptr::null_mut()), 0);
    assert_eq!(orbit_settings_count(ptr::null_mut()), 0);
}

#[test]
fn actions_share_one_draft_across_locales_and_never_write_until_save() {
    let dir = std::env::temp_dir()
        .canonicalize()
        .unwrap()
        .join(format!("orbit-bridge-{}", std::process::id()));
    fs::create_dir(&dir).unwrap();
    let mut window = Window::new(Draft::open_user(Some(dir.clone().into_os_string()), None));
    let index = window
        .controls
        .iter()
        .position(|c| c.key() == "media_alerts")
        .unwrap() as c_int;
    let ctx = (&raw mut window).cast();
    let action = |op, i, value: &CStr| orbit_settings_action(ctx, op, i, value.as_ptr());
    assert_eq!(orbit_settings_writable(ctx), 1);
    assert_eq!(action(0, index, c"not-bool"), 0);
    assert_eq!(action(0, -1, c"true"), 0);
    assert_eq!(action(0, index, c"false"), 1);
    assert_eq!(orbit_settings_dirty(ctx), 1);
    let path = dir.join("orbit/config.toml");
    assert!(!path.exists());
    for lang in 0..=1 {
        let mut row = std::mem::MaybeUninit::uninit();
        assert_eq!(orbit_settings_row(ctx, index, lang, row.as_mut_ptr()), 1);
        // SAFETY: the current row remains live until the next action.
        assert_eq!(unsafe { CStr::from_ptr(row.assume_init().value) }, c"false");
    }
    assert_eq!(action(5, 0, c""), 1);
    assert_eq!(fs::read_to_string(&path).unwrap(), "media_alerts = false\n");
    for (op, i) in [(1, index), (2, 3), (3, 0)] {
        assert_eq!(action(op, i, c""), 1);
        assert_eq!(orbit_settings_dirty(ctx), 1);
        assert_eq!(action(4, 0, c""), 1);
        assert_eq!(orbit_settings_dirty(ctx), 0);
    }
    fs::write(&path, "# external\n").unwrap();
    assert_eq!(action(0, index, c"true"), 1);
    assert_eq!(action(5, 0, c""), 0);
    assert_eq!(orbit_settings_problem(ctx), 1);
    assert_eq!(orbit_settings_dirty(ctx), 1);
    assert_eq!(action(6, 0, c""), 1);
    assert_eq!(orbit_settings_dirty(ctx), 0);
    assert_eq!(fs::read_to_string(path).unwrap(), "# external\n");
    fs::remove_dir_all(dir).unwrap();
}

struct Fixture {
    window: Window,
    dir: std::path::PathBuf,
}

impl Fixture {
    fn new(name: &str) -> Self {
        let dir = std::env::temp_dir()
            .canonicalize()
            .unwrap()
            .join(format!("orbit-reason-{}-{name}", std::process::id()));
        fs::create_dir(&dir).unwrap();
        let window = Window::new(Draft::open_user(Some(dir.clone().into_os_string()), None));
        assert!(window.draft.is_some());
        Self { window, dir }
    }

    fn index(&self, key: &str) -> c_int {
        self.window
            .controls
            .iter()
            .position(|c| c.key() == key)
            .expect(key) as c_int
    }

    fn action(&mut self, action: c_int, index: c_int, value: &CStr) {
        let ctx = (&raw mut self.window).cast();
        assert_eq!(orbit_settings_action(ctx, action, index, value.as_ptr()), 1);
    }

    fn set(&mut self, key: &str, value: &CStr) {
        self.action(SET, self.index(key), value);
    }

    fn reason(&mut self, key: &str, vi: c_int) -> String {
        let index = self.index(key);
        let ctx = (&raw mut self.window).cast();
        // SAFETY: every reason is NUL-terminated and copied before mutation.
        unsafe { CStr::from_ptr(orbit_settings_reason(ctx, index, vi)) }
            .to_str()
            .unwrap()
            .into()
    }

    fn value(&mut self, key: &str) -> String {
        let index = self.index(key);
        let ctx = (&raw mut self.window).cast();
        let mut row = std::mem::MaybeUninit::uninit();
        assert_eq!(orbit_settings_row(ctx, index, 0, row.as_mut_ptr()), 1);
        // SAFETY: row is initialized on success and copied before mutation.
        unsafe { CStr::from_ptr(row.assume_init().value) }
            .to_str()
            .unwrap()
            .into()
    }

    fn expect(&mut self, key: &str, editable: bool) {
        let en = self.reason(key, 0);
        let vi = self.reason(key, 1);
        assert_eq!(en.is_empty(), editable, "{key}: {en}");
        assert_eq!(vi.is_empty(), editable, "{key}: {vi}");
        if !editable {
            assert_ne!(en, vi, "{key}");
        }
    }
}

impl Drop for Fixture {
    fn drop(&mut self) {
        fs::remove_dir_all(&self.dir).unwrap();
    }
}

#[test]
fn review_tracks_only_edits_including_resets_and_explicit_defaults() {
    let mut f = Fixture::new("review");
    let path = f.dir.join("orbit/config.toml");
    let rows = |f: &Fixture| {
        f.window
            .controls
            .iter()
            .filter_map(|control| {
                let row = control.row(0);
                if row.changed == 0 {
                    return None;
                }
                // SAFETY: copy both strings from the borrowed control before editing.
                let text = |p| unsafe { CStr::from_ptr(p) }.to_str().unwrap().to_owned();
                Some((
                    text(row.key),
                    (
                        text(row.saved_value),
                        row.saved_explicit,
                        text(row.value),
                        row.explicit_value,
                        row.live,
                    ),
                ))
            })
            .collect::<std::collections::BTreeMap<_, _>>()
    };
    assert!(rows(&f).is_empty());
    f.set("offset_y", c"45");
    f.set("persist_shelf", c"true");
    f.set("compact_performance_style", c"minimal");
    let edits = rows(&f);
    assert_eq!(edits.len(), 3);
    assert_eq!(edits["offset_y"], ("45".into(), 0, "45".into(), 1, 1));
    assert_eq!(
        edits["persist_shelf"],
        ("false".into(), 0, "true".into(), 1, 0)
    );
    assert_eq!(
        edits["compact_performance_style"],
        ("gauges".into(), 0, "minimal".into(), 1, 1)
    );
    assert!(!path.exists());
    f.action(SAVE, 0, c"");
    assert!(rows(&f).is_empty());
    f.set("offset_y", c"8");
    f.set("offset_y", c"45");
    assert!(rows(&f).is_empty());
    f.action(RESET_ALL, 0, c"");
    assert_eq!(
        rows(&f)["persist_shelf"],
        ("true".into(), 1, "false".into(), 0, 0)
    );
    assert_eq!(rows(&f)["offset_y"], ("45".into(), 1, "45".into(), 0, 1));
    assert_eq!(
        rows(&f)["compact_performance_style"],
        ("minimal".into(), 1, "gauges".into(), 0, 1)
    );
    f.action(DISCARD, 0, c"");
    assert!(rows(&f).is_empty());
    assert!(!path.with_extension("toml.bak").exists());
}

#[test]
fn metric_colors_are_optional_live_edits_with_reset() {
    let mut f = Fixture::new("metric-colors");
    let path = f.dir.join("orbit/config.toml");
    for key in [
        "compact_performance_cpu_color",
        "compact_performance_ram_color",
        "compact_performance_cpu_temp_color",
        "compact_performance_gpu_color",
    ] {
        let index = f.index(key);
        assert_eq!(f.value(key), "");
        f.set(key, c"#000000");
        let row = f.window.controls[index as usize].row(0);
        assert_eq!((row.changed, row.explicit_value, row.live), (1, 1, 1));
        assert!(!fs::read_to_string(&path).is_ok_and(|text| text.contains(key)));
        f.action(SAVE, 0, c"");
        assert!(fs::read_to_string(&path).unwrap().contains(key));
        f.action(RESET, index, c"");
        let row = f.window.controls[index as usize].row(0);
        assert_eq!((row.changed, row.explicit_value, row.live), (1, 0, 1));
        assert_eq!(f.value(key), "");
        f.action(SAVE, 0, c"");
        assert!(!fs::read_to_string(&path).unwrap().contains(key));
    }
}

#[test]
fn review_checks_combined_constraints_without_saving() {
    let mut f = Fixture::new("invalid-review");
    let valid = |f: &mut Fixture| orbit_settings_review_valid((&raw mut f.window).cast()) != 0;
    f.set("app_notifications", c"true");
    assert!(!valid(&mut f));
    f.set("notification_backend", c"mirror");
    assert!(valid(&mut f));
    f.set("accent_color", c"not a color");
    assert!(!valid(&mut f));
    assert_eq!(f.value("accent_color"), "not a color");
    assert!(!f.dir.join("orbit/config.toml").exists());
}

#[test]
fn compact_metrics_keeps_order_and_saves_empty_without_resetting() {
    let mut f = Fixture::new("compact-metrics");
    let key = "compact_performance_metrics";
    let path = f.dir.join("orbit/config.toml");
    assert_eq!(f.value(key), "cpu,ram,cpu-temp,gpu");
    for metrics in [c"gpu,cpu-temp,ram", c""] {
        f.set(key, metrics);
        assert_eq!(f.value(key), metrics.to_str().unwrap());
        f.action(SAVE, 0, c"");
        assert_eq!(
            fs::read_to_string(&path).unwrap(),
            format!("{key} = {:?}\n", metrics.to_str().unwrap())
        );
    }
    f.action(RESET, f.index(key), c"");
    assert_eq!(f.value(key), "cpu,ram,cpu-temp,gpu");
    f.set(key, c"cpu,cpu");
    assert_eq!(orbit_settings_review_valid((&raw mut f.window).cast()), 0);
    assert!(fs::read_to_string(&path).unwrap().contains("\"\""));
}

#[test]
fn retry_checks_snapshot_without_writing_or_discarding_edits() {
    let mut f = Fixture::new("retry");
    let ready = |f: &mut Fixture| orbit_settings_can_retry((&raw mut f.window).cast()) != 0;
    let path = f.dir.join("orbit/config.toml");
    let backup = path.with_extension("toml.bak");
    assert!(!ready(&mut f));
    f.set("offset_y", c"9");
    f.action(SAVE, 0, c"");
    f.set("offset_y", c"10");
    f.action(SAVE, 0, c"");
    assert!(ready(&mut f));
    f.set("offset_y", c"11");
    assert!(!ready(&mut f));
    assert_eq!(f.value("offset_y"), "11");
    f.action(DISCARD, 0, c"");
    assert!(ready(&mut f));
    fs::write(&path, "# external\n").unwrap();
    assert!(!ready(&mut f));
    assert_eq!(fs::read_to_string(&path).unwrap(), "# external\n");
    assert_eq!(fs::read_to_string(backup).unwrap(), "offset_y = 9\n");
    fs::remove_file(path).unwrap();
    assert!(!ready(&mut f));
}

#[test]
fn availability_covers_the_catalog_without_locking_independent_controls() {
    let mut draft = Fixture::new("coverage");
    let keys: Vec<_> = draft
        .window
        .controls
        .iter()
        .map(|c| c.key().to_owned())
        .collect();
    assert_eq!(keys.len(), 149);
    for (key, value) in [
        ("monitor_mode", c"fixed"),
        ("reserve_space", c"true"),
        ("motion", c"dynamic"),
        ("cover_shape", c"rounded"),
        ("notification_backend", c"native"),
        ("app_notifications", c"true"),
        ("gpu_probe", c"true"),
        ("webcam", c"true"),
    ] {
        draft.set(key, value);
    }
    for key in &keys {
        draft.expect(key, true);
    }

    for key in [
        "app_notifications",
        "file_shelf",
        "calendar",
        "time_tools",
        "artwork",
        "quick_tools",
        "brightness_control",
        "audio_alerts",
        "scroll_volume",
        "low_battery_alerts",
        "hide_games",
        "hide_fullscreen",
        "player_switcher",
        "raise_player",
    ] {
        draft.set(key, c"false");
    }
    draft.set("monitor_mode", c"all");
    draft.set("motion", c"off");
    draft.set("cover_vinyl", c"true");
    let locked = [
        "monitor_connector",
        "auto_open",
        "hover_delay_ms",
        "hover_preview",
        "hover_growth",
        "bounce",
        "page_transition",
        "volume_step",
        "volume_feedback_ms",
        "cover_shape",
        "cover_radius",
        "cover_hover",
        "cover_blur",
        "cover_transition",
        "cover_accent",
        "tab_sources",
        "notification_backend",
        "allow_noctalia_handoff",
        "native_sound",
        "banner_seconds",
        "banner_hold",
        "banner_close",
        "app_fallback",
        "notification_center",
        "app_dnd",
        "hide_app_content",
        "allow_apps",
        "block_apps",
        "dnd_alerts",
        "low_battery_threshold",
        "lunar_dates",
        "month_slide",
        "calendar_events",
        "holiday_vietnam",
        "holiday_international",
        "holiday_lunar",
        "timer_progress",
        "timer_alerts",
        "countdown_minutes",
        "focus_minutes",
        "break_minutes",
        "shelf_edge",
        "shelf_add",
        "shelf_paste",
        "shelf_thumbnails",
        "persist_shelf",
        "shelf_capacity",
        "mic_level",
        "quick_wifi",
        "quick_bluetooth",
        "quick_mic",
        "quick_dnd",
        "system_metrics",
        "metric_cpu",
        "metric_ram",
        "metric_gpu",
        "metric_cpu_temp",
        "metric_gpu_temp",
        "metric_vram",
        "webcam_mirror",
        "webcam_large",
        "webcam_capture",
        "webcam_video",
        "webcam_mic",
        "favorites",
        "webcam_quality",
        "webcam_delay",
        "brightness_step",
        "favorite_apps",
        "game_apps",
        "hide_exceptions",
        "game_allow",
        "fullscreen_allow",
    ];
    for key in &keys {
        draft.expect(key, !locked.contains(&key.as_str()));
    }
    assert!(locked.iter().all(|key| keys.iter().any(|k| k == key)));
    let ctx = (&raw mut draft.window).cast();
    for pointer in [
        orbit_settings_reason(ctx, -1, 0),
        orbit_settings_reason(ptr::null_mut(), 0, 1),
    ] {
        // SAFETY: the ABI returns an empty C string for invalid requests.
        assert_eq!(unsafe { CStr::from_ptr(pointer) }, c"");
    }
}

#[test]
fn availability_tracks_parent_chains_and_reset_without_rewriting_children() {
    let mut draft = Fixture::new("parents");
    draft.expect("hover_delay_ms", false);
    draft.set("motion", c"dynamic");
    draft.expect("hover_delay_ms", true);
    draft.set("hover_delay_ms", c"325");
    draft.set("auto_open", c"false");
    assert_eq!(draft.reason("hover_delay_ms", 0), "Turn on Open on hover.");
    draft.set("motion", c"off");
    assert_eq!(draft.reason("hover_delay_ms", 0), "Choose Dynamic motion.");
    draft.set("motion", c"dynamic");
    draft.action(RESET, draft.index("auto_open"), c"");
    draft.expect("hover_delay_ms", true);
    assert_eq!(draft.value("hover_delay_ms"), "325");
    draft.action(RESET_GROUP, settings::Group::Motion as c_int, c"");
    draft.expect("hover_delay_ms", false);
    assert_eq!(draft.value("hover_delay_ms"), "140");

    draft.expect("webcam_quality", false);
    draft.set("webcam", c"true");
    draft.expect("webcam_quality", true);
    draft.set("webcam_quality", c"1080");
    draft.set("webcam_video", c"false");
    assert_eq!(
        draft.reason("webcam_quality", 0),
        "Turn on video recording."
    );
    draft.expect("webcam_delay", true);
    draft.set("webcam_capture", c"false");
    draft.expect("webcam_delay", false);
    draft.set("quick_tools", c"false");
    assert_eq!(draft.reason("webcam_quality", 0), "Turn on Quick Tools.");
    draft.expect("webcam", true);
    draft.expect("gpu_probe", true);
    draft.expect("clipboard_history", true);
    draft.set("quick_tools", c"true");
    draft.set("webcam_video", c"true");
    draft.expect("webcam_delay", true);
    draft.expect("webcam_quality", true);
    assert_eq!(draft.value("webcam_quality"), "1080");
    draft.action(RESET_ALL, 0, c"");
    draft.expect("webcam_quality", false);
    assert!(!draft.dir.join("orbit/config.toml").exists());
}

#[test]
fn availability_keeps_correction_paths_open_and_handles_runtime_alternatives() {
    let mut draft = Fixture::new("alternatives");
    draft.expect("monitor_connector", false);
    draft.set("monitor_mode", c"fixed");
    draft.expect("monitor_connector", true);
    draft.set("monitor_connector", c"bad connector");
    draft.set("monitor_mode", c"auto");
    draft.expect("monitor_connector", true);
    draft.action(RESET, draft.index("monitor_connector"), c"");
    draft.expect("monitor_connector", false);

    draft.expect("native_sound", false);
    draft.set("app_notifications", c"true");
    draft.set("notification_backend", c"mirror");
    draft.expect("native_sound", false);
    draft.expect("app_fallback", true);
    draft.expect("allow_noctalia_handoff", false);
    draft.set("notification_backend", c"native");
    draft.expect("allow_noctalia_handoff", true);
    draft.set("allow_noctalia_handoff", c"true");
    draft.set("notification_backend", c"mirror");
    draft.set("app_notifications", c"false");
    draft.expect("allow_noctalia_handoff", true);
    draft.expect("notification_backend", true);
    draft.set("allow_noctalia_handoff", c"false");
    draft.expect("allow_noctalia_handoff", false);
    draft.expect("notification_backend", false);

    draft.set("player_switcher", c"false");
    draft.expect("tab_sources", true);
    draft.set("raise_player", c"false");
    draft.expect("tab_sources", false);
    draft.set("player_switcher", c"true");
    draft.expect("tab_sources", true);
    draft.set("hide_games", c"false");
    draft.expect("hide_exceptions", true);
    draft.expect("fullscreen_allow", true);
    draft.set("fullscreen_alerts", c"false");
    draft.expect("fullscreen_allow", false);
    draft.set("fullscreen_allow", c"not-a-group");
    draft.expect("fullscreen_allow", true);
    draft.set("fullscreen_allow", c"none");
    draft.expect("fullscreen_allow", false);
    draft.set("cover_shape", c"rounded");
    draft.set("cover_radius", c"99");
    draft.set("cover_vinyl", c"true");
    draft.expect("cover_radius", true);
    draft.action(RESET, draft.index("cover_radius"), c"");
    draft.expect("cover_radius", false);
    draft.action(DISCARD, 0, c"");
    draft.expect("hide_exceptions", true);
    draft.expect("notification_backend", false);
}
