use super::*;
use std::fs;
use std::sync::atomic::{AtomicUsize, Ordering};

fn merged(text: &str, args: &[&str]) -> Vec<OsString> {
    let args = std::iter::once("orbit")
        .chain(args.iter().copied())
        .map(OsString::from);
    let merged = merge(args.collect(), || parse_explicit(text)).unwrap();
    merged.args
}

#[test]
fn native_options_and_config_types_stay_in_sync() {
    let mut schema = BTreeMap::new();
    for item in settings::all() {
        let kind = match item.kind {
            Kind::Bool => "NONE",
            Kind::Text(..) => "STRING",
            Kind::Range(..) | Kind::Numbers(..) => "INT",
        };
        assert!(schema.insert(item.native, kind).is_none());
    }
    // The native option table is the authority for names, types and ranges.
    let source = include_str!("../main.c");
    let entries = source.split_once("GOptionEntry entries[] = {").unwrap().1;
    for line in entries.lines().take_while(|line| !line.contains("{ 0 }")) {
        let Some((entry, rest)) = line.split_once("G_OPTION_ARG_") else {
            continue;
        };
        let name = entry.split('"').nth(1).unwrap();
        if matches!(name, "check-config" | "smoke" | "demo-media") {
            continue;
        }
        assert_eq!(schema.remove(name), rest.split(',').next(), "{name}");
    }
    assert!(schema.is_empty(), "{schema:?}");
}

#[test]
fn boolean_polarity_and_both_cli_directions() {
    for item in settings::all().filter(|s| s.kind == Kind::Bool) {
        let flag = item.native;
        let name = flag.strip_prefix("no-").unwrap_or(flag);
        let key = name.replace('-', "_");
        let positive = format!("--{name}");
        let negative = format!("--no-{name}");
        let native = format!("--{flag}");
        let inverse = if native == positive {
            &negative
        } else {
            &positive
        };
        let text = format!("{key} = {}", native == positive);
        assert_eq!(merged(&text, &[]), ["orbit", native.as_str()]);
        assert_eq!(merged(&text, &[inverse]), ["orbit"]);
        assert_eq!(merged("", &[inverse, &native]), ["orbit", native.as_str()]);
        assert_eq!(merged("", &[&native, inverse]), ["orbit"]);
    }
}

#[test]
fn explicit_values_win_and_option_like_values_stay_data() {
    let config = "motion = 'quick'\noffset_y = 20\nmedia_alerts = false";
    assert_eq!(
        merged(
            config,
            &["--motion", "smooth", "--offset-y=0", "--media-alerts"]
        ),
        ["orbit", "--motion", "smooth", "--offset-y=0"]
    );
    assert_eq!(
        merged(
            "font_family = '--webcam'",
            &["--game-apps", "--help", "--", "--webcam"]
        ),
        [
            "orbit",
            "--font-family=--webcam",
            "--game-apps",
            "--help",
            "--",
            "--webcam"
        ]
    );
    assert_eq!(
        merged("font_family = 'Noto Sans'\naccent_color = '#abcdef'", &[]),
        ["orbit", "--accent-color=#abcdef", "--font-family=Noto Sans"]
    );
    assert_eq!(merged("", &[]), ["orbit"]);
}

#[test]
fn invalid_inputs_do_not_leak_secret_values() {
    for text in [
        "motion = true",
        "webcam = 'false'",
        "offset_y = 2147483648",
        "smoke = true",
        "demo_media = true",
        "no_media_alerts = true",
        "motion = \"a\\u0000b\"",
        "motion = 'a'\nmotion = 'b'",
        "webcam = [true]",
        "[media]\nalerts = false",
        "motion = 'private",
    ] {
        let error = parse(text).unwrap_err();
        assert!(!error.contains("private"));
    }
    let args = vec!["orbit".into(), "--webcam=false".into()];
    assert!(merge(args, || parse_explicit("")).is_err());
}

#[test]
fn launch_options_cannot_turn_into_commands() {
    let args = ["orbit", "--no-webcam", "quit"].map(OsString::from);
    assert!(merge(args.into(), || parse_explicit("")).is_err());
    assert_eq!(
        merged("", &["--game-apps", "quit"]),
        ["orbit", "--game-apps", "quit"]
    );
}

#[test]
fn absolute_config_roots_only() {
    assert_eq!(
        config_path(Some("tmp".into()), Some("/home/test".into())),
        Some("/home/test/.config/orbit/config.toml".into())
    );
    assert_eq!(
        config_path(Some("/settings".into()), None),
        Some("/settings/orbit/config.toml".into())
    );
    assert_eq!(config_path(None, None), None);
}

struct ConfigFile(PathBuf);

impl ConfigFile {
    fn new(text: &str) -> Self {
        static NEXT: AtomicUsize = AtomicUsize::new(0);
        let dir = std::env::temp_dir().join(format!(
            "orbit-config-test-{}-{}",
            std::process::id(),
            NEXT.fetch_add(1, Ordering::Relaxed)
        ));
        fs::create_dir(&dir).unwrap();
        let file = Self(dir.join("config.toml"));
        file.write(text);
        file
    }

    fn write(&self, text: &str) {
        fs::write(&self.0, text).unwrap();
    }

    fn launch(&self, args: &[&str]) -> Result<(Vec<OsString>, Option<Reload>), String> {
        arguments_at(
            std::iter::once("orbit")
                .chain(args.iter().copied())
                .map(OsString::from)
                .collect(),
            || Some(self.0.clone()),
        )
    }
}

impl Drop for ConfigFile {
    fn drop(&mut self) {
        let _ = fs::remove_file(&self.0);
        let _ = fs::remove_dir(self.0.parent().unwrap());
    }
}

#[test]
fn reload_accepts_live_changes_and_removals() {
    let file = ConfigFile::new(
        "motion = 'smooth'\nbackground_color = '#112233'\naccent_color = '#445566'\n\
         background_opacity = 85\nnotch_border = true\nvolume_step = 8",
    );
    let (_, reload) = file.launch(&[]).unwrap();
    let reload = reload.unwrap();

    let next = "motion = \"smooth\" # same parsed value\nbackground_color = '#AABBCC'";
    file.write(next);
    let fingerprint = crate::ffi::snapshot_fingerprint(next.as_bytes());
    let result = reload.check(Some(&fingerprint), |args| {
        assert_eq!(
            args,
            ["orbit", "--background-color=#AABBCC", "--motion=smooth"]
        );
        // The validated arguments came from one snapshot, even if the file
        // changes while native validation is in progress.
        file.write("motion = 'off'\npersist_shelf = true");
        Ok(17)
    });
    assert_eq!(result, Ok((17, false)));
    assert_eq!(
        reload.check::<()>(Some(&fingerprint), |_| unreachable!()),
        Err(ReloadError::SnapshotMismatch)
    );
    assert_eq!(
        reload.check(None, Ok).unwrap_err(),
        ReloadError::Restart("Restart Orbit to apply changes to: persist_shelf.".into())
    );
}

#[test]
fn reload_callback_requires_matching_present_snapshot() {
    use crate::ffi::{OrbitLiveOptions, reload_callback, snapshot_fingerprint};
    use std::ffi::c_char;
    use std::ptr;

    let saved = "background_opacity = 80\r\n# Saved bytes\r\n";
    let file = ConfigFile::new(saved);
    let (_, reload) = file.launch(&[]).unwrap();
    let reload = reload.unwrap();
    let fingerprint = snapshot_fingerprint(saved.as_bytes());
    let mut options = OrbitLiveOptions::default();
    let mut diagnostic = [0 as c_char; 128];
    let mut invoke = |fingerprint: *const c_char| {
        // SAFETY: the reload state, digest and outputs outlive the callback.
        unsafe {
            reload_callback(
                ptr::from_ref(&reload).cast_mut().cast(),
                fingerprint,
                &mut options,
                diagnostic.as_mut_ptr(),
                diagnostic.len(),
            )
        }
    };
    assert_eq!(invoke(fingerprint.as_ptr().cast()), 0);
    // Equivalent TOML values aren't enough; the saved raw bytes must match.
    file.write("background_opacity = 80\n# External edit\n");
    assert_eq!(invoke(fingerprint.as_ptr().cast()), 3);
    // Legacy callers may still apply the current file without a fingerprint.
    assert_eq!(invoke(ptr::null()), 0);
    fs::remove_file(&file.0).unwrap();
    let empty = snapshot_fingerprint(b"");
    assert_eq!(invoke(empty.as_ptr().cast()), 3);
    file.write("");
    assert_eq!(invoke(empty.as_ptr().cast()), 0);
}

#[test]
fn saved_restart_change_blocks_later_live_edits_until_reverted() {
    let file = ConfigFile::new("expanded_clock = true");
    let (_, reload) = file.launch(&[]).unwrap();
    let reload = reload.unwrap();
    for color in ["#613583", "#112233"] {
        file.write(&format!(
            "background_color = '{color}'\nexpanded_clock = false\npersist_shelf = true"
        ));
        assert_eq!(
            reload.check(None, Ok).unwrap_err(),
            ReloadError::Restart("Restart Orbit to apply changes to: persist_shelf.".into())
        );
    }
    file.write("background_color = '#112233'\nexpanded_clock = false");
    let (args, overridden) = reload.check(None, Ok).unwrap();
    assert_eq!(
        args,
        ["orbit", "--background-color=#112233", "--no-expanded-clock"]
    );
    assert!(!overridden);
}

#[test]
fn reload_preserves_cli_precedence_for_restart_only_and_live_settings() {
    let file = ConfigFile::new(
        "motion = 'off'\noffset_y = 12\npersist_shelf = true\nmedia_alerts = false\nvolume_step = 10",
    );
    let (startup, reload) = file
        .launch(&[
            "--motion",
            "smooth",
            "--offset-y=8",
            "--no-persist-shelf",
            "--media-alerts",
            "--cover-accent",
            "--volume-step",
            "4",
        ])
        .unwrap();
    file.write(
        "motion = 'dynamic'\noffset_y = 9\npersist_shelf = false\ncover_accent = false\nvolume_step = 2",
    );
    let (candidate, overridden) = reload.unwrap().check(None, Ok).unwrap();
    assert!(overridden);
    assert_eq!(candidate, startup);
    assert_eq!(
        candidate,
        [
            "orbit",
            "--cover-accent",
            "--motion",
            "smooth",
            "--offset-y=8",
            "--volume-step",
            "4",
        ]
    );
}

#[test]
fn reload_only_reports_overrides_for_explicit_keys_in_the_validated_snapshot() {
    let file = ConfigFile::new("background_opacity = 80");
    let (_, reload) = file.launch(&["--webcam"]).unwrap();
    let reload = reload.unwrap();
    assert_eq!(reload.check(None, |_| Ok(())).unwrap(), ((), false));

    // A boolean equal to the built-in default is still an explicit file key.
    file.write("background_opacity = 80\nwebcam = false");
    assert_eq!(
        reload.check(None, |args| {
            assert_eq!(args, ["orbit", "--background-opacity=80", "--webcam"]);
            file.write("background_opacity = 90");
            Ok(())
        }),
        Ok(((), true))
    );
    assert_eq!(reload.check(None, |_| Ok(())).unwrap(), ((), false));
}

#[test]
fn reload_reports_native_errors_before_restart_keys_and_scopes_rust_errors() {
    let file = ConfigFile::new("motion = 'smooth'\npersist_shelf = true");
    let (_, reload) = file.launch(&[]).unwrap();
    let reload = reload.unwrap();
    file.write("motion = 'off'\nfont_family = 'private font'\nauto_restart = true");
    let diagnostic = "Native diagnostic — use --help.\n";
    assert_eq!(
        reload
            .check::<()>(None, |_| Err(diagnostic.into()))
            .unwrap_err(),
        ReloadError::Invalid(diagnostic.into())
    );
    assert_eq!(
        reload.check(None, |_| Ok(())).unwrap_err(),
        ReloadError::Restart(
            "Restart Orbit to apply changes to: auto_restart, persist_shelf.".into()
        )
    );

    file.write("motion = 'private");
    assert_eq!(
        reload.check::<()>(None, |_| unreachable!()).unwrap_err(),
        ReloadError::Invalid(format!("{}: invalid TOML near line 1", file.0.display()))
    );
}

#[test]
fn client_uses_its_original_args_and_help_still_bypasses_the_config() {
    let command = vec![OsString::from("orbit"), OsString::from("reload")];
    let (args, reload) = arguments_at(command.clone(), || unreachable!()).unwrap();
    assert_eq!(args, command);
    assert!(reload.is_none());

    let file = ConfigFile::new("motion = 'private");
    assert_eq!(file.launch(&["--help"]).unwrap().0, ["orbit", "--help"]);
    assert!(file.launch(&["--check-config"]).is_err());
}

#[test]
fn catalog_covers_both_languages_and_only_known_dependencies() {
    use settings::Group::*;
    let mut groups = BTreeMap::new();
    let mut keys = BTreeMap::new();
    for item in settings::all() {
        let key = item.name().replace('-', "_");
        assert!(keys.insert(key.clone(), item).is_none(), "{key}");
        *groups.entry(item.group).or_insert(0) += 1;
        for text in item.label.into_iter().chain(item.description) {
            assert!(!text.trim().is_empty() && !text.contains('\0'), "{key}");
        }
        assert_ne!(item.description[0], item.description[1], "{key}");
        for value in ["[]", "false", "1", "'value'"] {
            let correct = match item.kind {
                Kind::Bool => value == "false",
                Kind::Numbers(..) | Kind::Range(..) => value == "1",
                Kind::Text(..) => value == "'value'",
            };
            assert_eq!(
                parse(&format!("{key} = {value}")).is_ok(),
                correct,
                "{key}: {value}"
            );
        }
    }
    assert_eq!(keys.len(), 149);
    assert_eq!(
        groups,
        BTreeMap::from([
            (General, 15),
            (Appearance, 13),
            (Motion, 13),
            (Media, 21),
            (Notifications, 33),
            (Calendar, 13),
            (Shelf, 7),
            (QuickTools, 27),
            (Advanced, 7)
        ])
    );
    for (key, item) in &keys {
        for &parent in item.depends_on {
            assert!(
                parent != key && keys.contains_key(parent),
                "{key}: {parent}"
            );
        }
    }
    let live: Vec<_> = keys
        .iter()
        .filter(|(_, s)| settings::is_live(s.name()))
        .map(|(k, _)| k.as_str())
        .collect();
    assert_eq!(live.len(), 143);
    for key in [
        "expanded_clock",
        "offset_y",
        "font_family",
        "motion",
        "page_order",
        "app_dnd",
        "favorite_apps",
        "banner_seconds",
        "compact_hold_seconds",
        "compact_remember_pin",
        "compact_performance_style",
        "compact_performance_metrics",
        "compact_performance_cpu_color",
        "compact_performance_ram_color",
        "compact_performance_cpu_temp_color",
        "compact_performance_gpu_color",
    ] {
        assert!(live.contains(&key), "{key}");
    }
    for key in [
        "app_notifications",
        "notification_backend",
        "allow_noctalia_handoff",
        "auto_restart",
        "file_shelf",
        "persist_shelf",
    ] {
        assert!(!live.contains(&key), "{key}");
    }
}

#[test]
fn every_value_option_allows_separate_and_inline_cli_overrides() {
    for item in settings::all() {
        let name = item.name();
        let key = name.replace('-', "_");
        let (old, new) = match item.kind {
            Kind::Bool => continue,
            Kind::Numbers(..) | Kind::Range(..) => ("1", "2"),
            Kind::Text(..) => ("'old'", "--webcam"),
        };
        let text = format!("{key} = {old}");
        let flag = format!("--{name}");
        let inline = format!("{flag}={new}");
        assert_eq!(merged(&text, &[&flag, new]), ["orbit", &flag, new]);
        assert_eq!(merged(&text, &[&inline]), ["orbit", &inline]);
    }
}
