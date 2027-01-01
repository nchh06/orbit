use super::*;
use std::ffi::CString;
use std::fs;
use std::io::ErrorKind;
use std::os::unix::fs::{DirBuilderExt, FileTypeExt, PermissionsExt, symlink};
use std::path::{Path, PathBuf};
use std::sync::atomic::{AtomicUsize, Ordering};
use std::sync::mpsc;
use std::thread;
use std::time::Duration;

const ORIGINAL: &[u8] = b"# Original settings\r\noffset_y  =  0";
const PREVIOUS_BACKUP: &[u8] = b"offset_y = 42\n";

pub(super) struct TempDir(pub(super) PathBuf);

impl TempDir {
    pub(super) fn new() -> Self {
        static NEXT: AtomicUsize = AtomicUsize::new(0);
        let root = std::env::temp_dir().canonicalize().unwrap();
        loop {
            let path = root.join(format!(
                "orbit-storage-test-{}-{}",
                std::process::id(),
                NEXT.fetch_add(1, Ordering::Relaxed),
            ));
            match fs::DirBuilder::new().mode(0o700).create(&path) {
                Ok(()) => return Self(path),
                Err(err) if err.kind() == ErrorKind::AlreadyExists => continue,
                Err(err) => panic!("could not create test directory: {err}"),
            }
        }
    }

    fn config(&self) -> PathBuf {
        self.0.join("config.toml")
    }

    fn backup(&self) -> PathBuf {
        self.0.join("config.toml.bak")
    }
}

impl Drop for TempDir {
    fn drop(&mut self) {
        let _ = fs::remove_dir_all(&self.0);
    }
}

fn permissions(path: &Path) -> u32 {
    fs::metadata(path).unwrap().permissions().mode() & 0o777
}

fn assert_missing(path: &Path) {
    assert_eq!(
        fs::symlink_metadata(path).unwrap_err().kind(),
        ErrorKind::NotFound,
        "{path:?}"
    );
}

fn set_offset(draft: &mut Draft, offset: i64) {
    draft.set("offset_y", offset.into()).unwrap();
}

#[test]
fn every_preference_survives_reopening_even_when_its_parent_is_off() {
    use settings::Domain;

    let dir = TempDir::new();
    let mut draft = Draft::open(dir.config()).unwrap();
    let mut expected = BTreeMap::new();
    for item in settings::all() {
        let key = item.name().replace('-', "_");
        let value = match item.kind {
            Kind::Bool => Value::from(matches!(key.as_str(), "webcam_mic" | "native_sound")),
            Kind::Range(default, ..) | Kind::Numbers(default, _) => Value::from(i64::from(default)),
            Kind::Text(default, domain) => Value::from(match domain {
                Domain::Connector => "DP-1",
                Domain::Color => "#6C55DF",
                Domain::Font => "Test Sans",
                Domain::Csv => "example",
                Domain::Choice(options) => default.unwrap_or(options[0]),
                Domain::Alerts | Domain::Pages | Domain::OrderedSubset(_) => default.unwrap(),
            }),
        };
        draft.set(&key, value.clone()).unwrap();
        expected.insert(key, value.to_string());
    }
    assert_eq!(expected.len(), 149);
    assert_missing(&dir.config());
    draft.save().unwrap();
    drop(draft);
    let reopened = Draft::open(dir.config()).unwrap();
    for (key, value) in expected {
        assert_eq!(reopened.get(&key).unwrap().to_string(), value, "{key}");
    }
    assert!(!reopened.is_dirty());
}

#[test]
fn missing_config_stays_absent_until_first_save_with_private_modes() {
    let dir = TempDir::new();
    let parent = dir.0.join("orbit");
    let path = parent.join("config.toml");
    let mut draft = Draft::open_user(Some(dir.0.clone().into_os_string()), None).unwrap();
    assert_eq!(draft.text(), "");
    assert!(!draft.is_dirty());
    draft.save().unwrap();
    assert_missing(&parent);
    set_offset(&mut draft, 5);
    assert_missing(&parent);

    draft.save().unwrap();

    assert_eq!(permissions(&parent), 0o700);
    assert_eq!(permissions(&path), 0o600);
    assert_missing(&parent.join("config.toml.bak"));
    assert_eq!(fs::read(&path).unwrap(), draft.text().as_bytes());
    assert!(!draft.is_dirty());
    assert_eq!(Draft::open(path).unwrap().text(), draft.text());
}

#[test]
fn each_save_backs_up_the_exact_previous_bytes_and_leaves_parent_mode() {
    let dir = TempDir::new();
    let parent = dir.0.join("existing");
    fs::create_dir(&parent).unwrap();
    fs::set_permissions(&parent, fs::Permissions::from_mode(0o750)).unwrap();
    let path = parent.join("config.toml");
    let backup = parent.join("config.toml.bak");
    fs::write(&path, ORIGINAL).unwrap();
    fs::set_permissions(&path, fs::Permissions::from_mode(0o640)).unwrap();
    let mut draft = Draft::open(path.clone()).unwrap();

    let mut previous = ORIGINAL.to_vec();
    for offset in [5, 10, 15] {
        set_offset(&mut draft, offset);
        draft.save().unwrap();
        assert_eq!(fs::read(&backup).unwrap(), previous);
        assert_eq!(permissions(&backup), 0o600);
        assert_eq!(permissions(&path), 0o600);
        assert_eq!(permissions(&parent), 0o750);
        let saved = fs::read(&path).unwrap();
        assert_ne!(saved, previous);
        assert_eq!(saved, draft.text().as_bytes());
        previous = saved;
    }
}

#[test]
fn stale_edit_creation_and_deletion_keep_the_draft_until_reload() {
    let external: &[u8] = b"offset_y = 7\n";
    for (before, after) in [
        (Some(&b"offset_y = 0\n"[..]), Some(external)),
        (None, Some(external)),
        (Some(ORIGINAL), None),
    ] {
        let dir = TempDir::new();
        let path = dir.config();
        let backup = dir.backup();
        if let Some(bytes) = before {
            fs::write(&path, bytes).unwrap();
        }
        fs::write(&backup, PREVIOUS_BACKUP).unwrap();
        let mut draft = Draft::open(path.clone()).unwrap();
        set_offset(&mut draft, 5);
        let pending = draft.text();

        if let Some(bytes) = after {
            fs::write(&path, bytes).unwrap();
        } else {
            fs::remove_file(&path).unwrap();
        }
        let err = draft.save().unwrap_err();
        assert!(matches!(err, Error::Conflict), "got {err:?}");
        assert!(draft.is_dirty());
        assert_eq!(draft.text(), pending);
        if let Some(bytes) = after {
            assert_eq!(fs::read(&path).unwrap(), bytes);
        } else {
            assert_missing(&path);
        }
        assert_eq!(fs::read(&backup).unwrap(), PREVIOUS_BACKUP);

        draft.reload().unwrap();
        assert!(!draft.is_dirty());
        assert_eq!(draft.text().as_bytes(), after.unwrap_or_default());
        set_offset(&mut draft, 9);
        draft.save().unwrap();
        assert_eq!(fs::read(&path).unwrap(), draft.text().as_bytes());
    }
}

#[test]
fn read_only_file_is_not_replaced() {
    let dir = TempDir::new();
    let path = dir.config();
    fs::write(&path, ORIGINAL).unwrap();
    fs::set_permissions(&path, fs::Permissions::from_mode(0o444)).unwrap();
    let mut draft = Draft::open(path.clone()).unwrap();
    set_offset(&mut draft, 5);

    assert!(draft.save().is_err());
    assert!(draft.is_dirty());
    assert_eq!(fs::read(&path).unwrap(), ORIGINAL);
    assert_eq!(permissions(&path), 0o444);
    assert_missing(&dir.backup());
}

#[test]
fn config_symlink_is_rejected_including_when_dangling() {
    let dir = TempDir::new();
    let path = dir.config();
    let target = dir.0.join("target.toml");
    let mut draft = Draft::open(path.clone()).unwrap();
    set_offset(&mut draft, 5);
    fs::write(&target, ORIGINAL).unwrap();
    symlink(&target, &path).unwrap();

    assert!(Draft::open(path.clone()).is_err());
    assert!(draft.save().is_err());
    assert!(draft.is_dirty());
    assert_eq!(fs::read(&target).unwrap(), ORIGINAL);
    assert_eq!(fs::read_link(&path).unwrap(), target);
    fs::remove_file(&target).unwrap();
    assert!(Draft::open(path.clone()).is_err());
    assert_eq!(fs::read_link(&path).unwrap(), target);
    assert_missing(&target);
    assert_missing(&dir.backup());
}

#[test]
fn symlink_parent_is_rejected_at_open_and_save() {
    let dir = TempDir::new();
    let parent = dir.0.join("orbit");
    let path = parent.join("config.toml");
    let mut draft = Draft::open(path.clone()).unwrap();
    set_offset(&mut draft, 5);
    let target = dir.0.join("target");
    fs::create_dir(&target).unwrap();
    fs::write(target.join("config.toml"), ORIGINAL).unwrap();
    symlink(&target, &parent).unwrap();

    assert!(Draft::open(path).is_err());
    assert!(draft.save().is_err());
    assert!(draft.is_dirty());
    assert_eq!(fs::read_link(&parent).unwrap(), target);
    assert_eq!(fs::read(target.join("config.toml")).unwrap(), ORIGINAL);
    assert_missing(&target.join("config.toml.bak"));
}

#[test]
fn symlink_backup_blocks_save_without_writing_its_target() {
    let dir = TempDir::new();
    let path = dir.config();
    let backup = dir.backup();
    let target = dir.0.join("backup-target.toml");
    fs::write(&path, ORIGINAL).unwrap();
    fs::write(&target, PREVIOUS_BACKUP).unwrap();
    let mut draft = Draft::open(path.clone()).unwrap();
    set_offset(&mut draft, 5);
    symlink(&target, &backup).unwrap();

    assert!(draft.save().is_err());
    assert!(draft.is_dirty());
    assert_eq!(fs::read(&path).unwrap(), ORIGINAL);
    assert_eq!(fs::read_link(&backup).unwrap(), target);
    assert_eq!(fs::read(&target).unwrap(), PREVIOUS_BACKUP);
}

#[test]
fn fifo_with_no_writer_is_rejected_without_blocking() {
    let dir = TempDir::new();
    let path = dir.config();
    let c_path = CString::new(path.as_os_str().as_encoded_bytes()).unwrap();
    // The C string remains live for the call, and the path is inside our test directory.
    let result = unsafe { libc::mkfifo(c_path.as_ptr(), 0o600) };
    assert_eq!(result, 0, "mkfifo: {}", std::io::Error::last_os_error());

    let (send, receive) = mpsc::channel();
    let fifo = path.clone();
    thread::spawn(move || send.send(Draft::open(fifo).is_err()).unwrap());
    assert!(
        receive
            .recv_timeout(Duration::from_secs(5))
            .expect("opening the FIFO must not block")
    );
    assert!(fs::symlink_metadata(&path).unwrap().file_type().is_fifo());
    assert_missing(&dir.backup());
}

#[test]
fn invalid_source_is_rejected_without_rewriting_it_or_its_backup() {
    let dir = TempDir::new();
    let path = dir.config();
    let backup = dir.backup();
    fs::write(&backup, PREVIOUS_BACKUP).unwrap();
    for bytes in [&b"offset_y = ["[..], b"unknown_setting = 5\n", b"# \xff\n"] {
        fs::write(&path, bytes).unwrap();
        assert!(Draft::open(path.clone()).is_err());
        assert_eq!(fs::read(&path).unwrap(), bytes);
        assert_eq!(fs::read(&backup).unwrap(), PREVIOUS_BACKUP);
    }
}

#[test]
fn invalid_candidate_cannot_change_the_config_or_backup() {
    let dir = TempDir::new();
    let path = dir.config();
    let backup = dir.backup();
    fs::write(&path, ORIGINAL).unwrap();
    fs::write(&backup, PREVIOUS_BACKUP).unwrap();
    let mut draft = Draft::open(path.clone()).unwrap();
    set_offset(&mut draft, -1);
    assert!(draft.save().is_err());
    assert!(draft.is_dirty());
    assert_eq!(fs::read(&path).unwrap(), ORIGINAL);
    assert_eq!(fs::read(&backup).unwrap(), PREVIOUS_BACKUP);
}

#[test]
fn reads_and_saves_at_64_kib_but_rejects_larger_input() {
    const MAX_BYTES: usize = 64 * 1024;
    let dir = TempDir::new();
    let path = dir.config();
    let backup = dir.backup();
    let prefix = "offset_y = 0\n#";
    let text = format!("{prefix}{}\n", "a".repeat(MAX_BYTES - prefix.len() - 1));
    assert_eq!(text.len(), MAX_BYTES);
    fs::write(&path, &text).unwrap();
    let mut draft = Draft::open(path.clone()).unwrap();
    set_offset(&mut draft, 5);
    draft.save().unwrap();
    let saved = fs::read(&path).unwrap();
    assert_eq!(saved.len(), MAX_BYTES);
    assert_eq!(fs::read(&backup).unwrap(), text.as_bytes());

    set_offset(&mut draft, 10);
    assert!(draft.save().is_err());
    assert!(draft.is_dirty());
    assert_eq!(fs::read(&path).unwrap(), saved);
    assert_eq!(fs::read(&backup).unwrap(), text.as_bytes());

    let oversized = text + "\n";
    fs::write(&path, &oversized).unwrap();
    assert!(Draft::open(path.clone()).is_err());
    assert_eq!(fs::read(&path).unwrap(), oversized.as_bytes());
}

#[test]
fn empty_file_is_not_a_missing_file_and_clean_save_does_not_rotate_backup() {
    let dir = TempDir::new();
    fs::write(dir.config(), b"").unwrap();
    let mut draft = Draft::open(dir.config()).unwrap();
    set_offset(&mut draft, 10);
    draft.save().unwrap();
    assert_eq!(fs::read(dir.backup()).unwrap(), b"");
    draft.save().unwrap();
    assert_eq!(fs::read(dir.backup()).unwrap(), b"");
    draft.reset_all();
    assert_eq!(fs::read_to_string(dir.config()).unwrap(), "offset_y = 10\n");
    draft.save().unwrap();
    assert_eq!(fs::read(dir.config()).unwrap(), b"");
    assert_eq!(fs::read_to_string(dir.backup()).unwrap(), "offset_y = 10\n");
}

#[test]
fn draft_resolves_user_roots_like_the_launcher() {
    let dir = TempDir::new();
    let draft = Draft::open_user(
        Some("relative".into()),
        Some(dir.0.clone().into_os_string()),
    )
    .unwrap();
    assert_eq!(draft.path, dir.0.join(".config/orbit/config.toml"));
    assert!(Draft::open_user(None, None).is_err());
}

#[test]
fn invalid_external_change_does_not_replace_a_draft_on_reload() {
    let dir = TempDir::new();
    fs::write(dir.config(), ORIGINAL).unwrap();
    let mut draft = Draft::open(dir.config()).unwrap();
    set_offset(&mut draft, 8);
    let pending = draft.text();
    fs::write(dir.config(), "offset_y = -1").unwrap();
    assert!(matches!(draft.reload(), Err(Error::Invalid(_))));
    assert!(draft.is_dirty());
    assert_eq!(draft.text(), pending);
    assert!(matches!(draft.save(), Err(Error::Conflict)));
    assert_missing(&dir.backup());
}
