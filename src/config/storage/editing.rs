use super::*;

// These tests exercise editing without opening a path, even for invalid input.
fn draft(text: &str) -> Draft {
    Draft {
        saved: Some(document(text.into()).unwrap()),
        path: PathBuf::new(),
        edits: BTreeMap::new(),
    }
}

#[test]
fn edits_preserve_quoted_keys_comments_crlf_and_original_spelling() {
    let source = "# Đồng hồ\r\n  'offset_y'  = 0x2d  # px\r\n\"motion\" = 'off' # end";
    let mut d = draft(source);
    d.set("offset_y", 45.into()).unwrap();
    assert!(!d.is_dirty());
    d.set("offset_y", 12.into()).unwrap();
    assert_eq!(d.text(), source.replace("0x2d", "12"));
    d.set("motion", "dynamic".into()).unwrap();
    d.set("media_alerts", false.into()).unwrap();
    assert_eq!(
        d.text(),
        "# Đồng hồ\r\n  'offset_y'  = 12  # px\r\n\"motion\" = \"dynamic\" # end\r\nmedia_alerts = false\r\n"
    );
    d.reset("media_alerts").unwrap();
    d.set("offset_y", 45.into()).unwrap();
    d.set("motion", "off".into()).unwrap();
    assert!(!d.is_dirty());
    assert_eq!(d.text(), source);
}

#[test]
fn reset_only_removes_selected_keys_and_discard_restores_every_byte() {
    let source =
        "# Music\nmedia_alerts = false # quiet\nvolume_step = 3\n# Appearance\nshadow = true\n";
    let mut d = draft(source);
    d.set("media_alerts", true.into()).unwrap();
    d.set("spectrum", false.into()).unwrap();
    d.set("offset_y", 9.into()).unwrap();
    d.reset_group(Group::Media);
    let after = document(d.text()).unwrap();
    assert_eq!(after.as_table().len(), 2);
    assert_eq!(after["offset_y"].as_integer(), Some(9));
    assert_eq!(after["shadow"].as_bool(), Some(true));
    assert!(d.get("media_alerts").is_none());
    assert!(d.get("spectrum").is_none());
    d.reset_all();
    assert!(document(d.text()).unwrap().as_table().is_empty());
    for comment in ["# Music", "# quiet", "# Appearance"] {
        assert!(d.text().contains(comment));
    }
    d.discard();
    assert!(!d.is_dirty());
    assert_eq!(d.text(), source);
}

#[test]
fn native_validation_runs_on_the_combined_draft_before_disk_access() {
    let mut d = draft("");
    d.set("app_notifications", true.into()).unwrap();
    assert!(matches!(d.save(), Err(Error::Invalid(_))));
    assert!(d.is_dirty());
    d.set("notification_backend", "native".into()).unwrap();
    document(d.text()).unwrap();
    d.set("volume_step", 16.into()).unwrap();
    assert!(matches!(d.save(), Err(Error::Invalid(_))));
    d.reset("volume_step").unwrap();
    d.set("offset_y", i64::from(i32::MAX).into()).unwrap();
    d.set("reserve_space", true.into()).unwrap();
    assert!(matches!(d.save(), Err(Error::Invalid(_))));
    d.discard();
    assert!(d.text().is_empty());
}

#[test]
fn values_cannot_insert_other_settings_or_leak_into_errors() {
    let mut d = draft("game_apps = '''one\ntwo''' # retained\n");
    for key in [
        "unknown",
        "media-alerts",
        "no_media_alerts",
        "motion\nwebcam",
    ] {
        assert!(d.set(key, true.into()).is_err());
        assert!(d.reset(key).is_err());
    }
    assert!(d.set("motion", false.into()).is_err());
    assert!(d.set("clock_font", "private\0data".into()).is_err());
    assert!(!d.is_dirty());
    let text = "one\"\nwebcam = true\n# private";
    d.set(
        "game_apps",
        Value::from(text).decorated("", "\nwebcam = true"),
    )
    .unwrap();
    let checked = document(d.text()).unwrap();
    assert_eq!(checked.as_table().len(), 1);
    assert_eq!(checked["game_apps"].as_str(), Some(text));
    assert!(d.text().contains("# retained"));
    for invalid in [
        "private = true",
        "motion = 'private",
        "motion = 'private'",
        "motion = ['private']",
    ] {
        let error = document(format!("# header\n{invalid}")).unwrap_err();
        assert!(!error.to_string().contains("private"));
    }
}

#[test]
fn resetting_a_key_does_not_accumulate_blank_lines() {
    let mut d = draft("# heading\r\n  motion = 'off' \r\n  offset_y = 42 # keep\r\nshadow=true");
    d.reset("motion").unwrap();
    assert_eq!(
        d.text(),
        "# heading\r\n  offset_y = 42 # keep\r\nshadow=true"
    );
    d.reset_all();
    assert_eq!(d.text(), "# heading\r\n# keep\r\n");
    let mut bare = draft("offset_y=1\n");
    bare.reset_all();
    assert!(bare.text().is_empty());
}

#[test]
fn full_catalog_round_trips_without_inverting_negative_switches() {
    let mut d = draft("# test\n");
    for item in settings::all() {
        let key = item.name().replace('-', "_");
        let value = match item.kind {
            Kind::Bool => Value::from(!item.default_enabled().unwrap()),
            Kind::Range(n, ..) | Kind::Numbers(n, _) => Value::from(i64::from(n)),
            Kind::Text(Some(s), _) => Value::from(s),
            Kind::Text(None, domain) => Value::from(match domain {
                settings::Domain::Color => "#123456",
                settings::Domain::Connector => "DP-1",
                settings::Domain::Choice(_) => "native",
                _ => "Fixture",
            }),
        };
        d.set(&key, value).unwrap();
    }
    let text = d.text();
    let checked = document(text.clone()).unwrap();
    assert_eq!(checked.as_table().len(), settings::all().count());
    let options = parse(&text).unwrap();
    for item in settings::all().filter(|item| item.kind == Kind::Bool) {
        assert_eq!(
            options[item.name()],
            OsString::from(format!("--{}", item.native))
        );
    }
    d.reset_all();
    assert!(!d.is_dirty());
    assert_eq!(d.text(), "# test\n");
}
