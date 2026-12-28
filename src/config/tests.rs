use super::*;
use std::fs;
use std::sync::atomic::{AtomicUsize, Ordering};

fn merged(text: &str, args: &[&str]) -> Vec<OsString> {
    let args = std::iter::once("orbit")
        .chain(args.iter().copied())
        .map(OsString::from);
    merge(args.collect(), || parse(text)).unwrap().args
}

#[test]
fn native_options_and_config_types_stay_in_sync() {
    let mut schema = BTreeMap::new();
    for (options, kind) in [(FLAGS, "NONE"), (TEXT, "STRING"), (NUMBERS, "INT")] {
        for name in options.split_whitespace() {
            assert!(schema.insert(name, kind).is_none());
        }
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
    for flag in FLAGS.split_whitespace() {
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
    assert!(merge(vec!["orbit".into(), "--webcam=false".into()], || parse("")).is_err());
}

#[test]
fn launch_options_cannot_turn_into_commands() {
    let args = ["orbit", "--no-webcam", "quit"].map(OsString::from);
    assert!(merge(args.into(), || parse("")).is_err());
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

    file.write("motion = \"smooth\" # same parsed value\nbackground_color = '#AABBCC'");
    let result = reload.check(|args| {
        assert_eq!(
            args,
            ["orbit", "--background-color=#AABBCC", "--motion=smooth"]
        );
        // The validated arguments came from one snapshot, even if the file
        // changes while native validation is in progress.
        file.write("motion = 'off'");
        Ok(17)
    });
    assert_eq!(result, Ok(17));
    assert_eq!(
        reload.check(Ok).unwrap_err(),
        "Restart Orbit to apply changes to: motion."
    );
}

#[test]
fn reload_preserves_cli_precedence_for_restart_only_and_live_settings() {
    let file = ConfigFile::new(
        "motion = 'off'\noffset_y = 12\nwebcam = true\nmedia_alerts = false\nvolume_step = 10",
    );
    let (startup, reload) = file
        .launch(&[
            "--motion",
            "smooth",
            "--offset-y=8",
            "--no-webcam",
            "--media-alerts",
            "--cover-accent",
            "--volume-step",
            "4",
        ])
        .unwrap();
    file.write(
        "motion = 'dynamic'\noffset_y = 9\nwebcam = false\ncover_accent = false\nvolume_step = 2",
    );
    let candidate = reload.unwrap().check(Ok).unwrap();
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
fn reload_reports_native_errors_before_restart_keys_and_scopes_rust_errors() {
    let file = ConfigFile::new("motion = 'smooth'\ncover_accent = true");
    let (_, reload) = file.launch(&[]).unwrap();
    let reload = reload.unwrap();
    file.write("motion = 'off'\nfont_family = 'private font'");
    let diagnostic = "Native diagnostic — use --help.\n";
    assert_eq!(
        reload.check::<()>(|_| Err(diagnostic.into())).unwrap_err(),
        diagnostic
    );
    assert_eq!(
        reload.check(|_| Ok(())).unwrap_err(),
        "Restart Orbit to apply changes to: cover_accent, font_family, motion."
    );

    file.write("motion = 'private");
    assert_eq!(
        reload.check::<()>(|_| unreachable!()).unwrap_err(),
        format!("{}: invalid TOML near line 1", file.0.display())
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
