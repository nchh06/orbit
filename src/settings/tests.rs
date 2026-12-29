use super::*;
use std::fs;
use std::ptr;

#[test]
fn bridge_exposes_the_catalog_and_rejects_invalid_requests() {
    let mut window = Window::new(Err(Error::Invalid("Invalid TOML near line 2".into())));
    let ctx = (&raw mut window).cast();
    assert_eq!(orbit_settings_count(ctx), 141);
    assert_eq!(orbit_settings_writable(ctx), 0);
    assert_eq!(orbit_settings_dirty(ctx), 0);
    for lang in 0..=1 {
        // SAFETY: no action invalidates the borrowed strings during this loop.
        let error = unsafe { CStr::from_ptr(orbit_settings_error(ctx, lang)) };
        assert!(error.to_str().unwrap().contains('2'));
        for i in 0..141 {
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
