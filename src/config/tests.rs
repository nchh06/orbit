use super::*;

fn merged(text: &str, args: &[&str]) -> Vec<OsString> {
    let args = std::iter::once("orbit")
        .chain(args.iter().copied())
        .map(OsString::from);
    merge(args.collect(), || parse(text)).unwrap()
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
