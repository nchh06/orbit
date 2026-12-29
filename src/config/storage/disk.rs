use super::Error;
use crate::config::LIMIT;
use std::ffi::{CStr, CString, OsStr};
use std::fs::{File, Metadata};
use std::io::{self, ErrorKind, Read, Write};
use std::os::fd::{AsRawFd, FromRawFd};
use std::os::unix::{ffi::OsStrExt, fs::MetadataExt};
use std::path::{Component, Path};
use std::sync::atomic::{AtomicU64, Ordering};

fn name(value: &OsStr) -> Result<CString, Error> {
    CString::new(value.as_bytes()).map_err(|_| Error::Invalid("invalid configuration path".into()))
}

fn last_error(result: libc::c_int) -> io::Result<()> {
    if result == -1 {
        Err(io::Error::last_os_error())
    } else {
        Ok(())
    }
}

fn open_at(dir: &File, name: &CStr, flags: libc::c_int, mode: libc::mode_t) -> io::Result<File> {
    // Every path here is a single component relative to an already opened directory.
    let fd = unsafe {
        libc::openat(
            dir.as_raw_fd(),
            name.as_ptr(),
            flags | libc::O_NOFOLLOW | libc::O_CLOEXEC,
            mode,
        )
    };
    last_error(fd)?;
    Ok(unsafe { File::from_raw_fd(fd) })
}

fn syncable(dir: &File) -> io::Result<File> {
    open_at(dir, c".", libc::O_RDONLY | libc::O_DIRECTORY, 0)
}

fn directory(path: &Path, create: bool) -> Result<Option<File>, Error> {
    let mut dir = File::open(if path.is_absolute() { "/" } else { "." })?;
    for part in path.components() {
        let component = match part {
            Component::Normal(part) => name(part)?,
            Component::ParentDir => c"..".to_owned(),
            _ => continue,
        };
        let open = || open_at(&dir, &component, libc::O_DIRECTORY | libc::O_PATH, 0);
        dir = match open() {
            Ok(next) => next,
            Err(err) if err.kind() == ErrorKind::NotFound && !create => return Ok(None),
            Err(err) if err.kind() == ErrorKind::NotFound => {
                writable(&dir, c".", &dir.metadata()?)?;
                let created = match last_error(unsafe {
                    libc::mkdirat(dir.as_raw_fd(), component.as_ptr(), 0o700)
                }) {
                    Ok(()) => true,
                    Err(err) if err.kind() == ErrorKind::AlreadyExists => false,
                    Err(err) => return Err(err.into()),
                };
                let next = open()?;
                if created {
                    // A restrictive umask can remove owner permissions. Fail
                    // closed rather than chmod a directory another process
                    // may have installed between mkdir and open.
                    if next.metadata()?.mode() & 0o777 != 0o700 {
                        return Err(io::Error::from(ErrorKind::PermissionDenied).into());
                    }
                    syncable(&next)?.sync_all()?;
                    syncable(&dir)?.sync_all()?;
                }
                next
            }
            Err(err) => return Err(err.into()),
        };
    }
    Ok(Some(dir))
}

fn metadata(dir: &File, name: &CStr) -> io::Result<Option<Metadata>> {
    // O_PATH inspects an entry without opening a device or blocking on a FIFO.
    match open_at(dir, name, libc::O_PATH, 0) {
        Ok(file) => file.metadata().map(Some),
        Err(err) if err.kind() == ErrorKind::NotFound => Ok(None),
        Err(err) => Err(err),
    }
}

fn regular(meta: &Metadata) -> Result<(), Error> {
    if meta.is_file() {
        Ok(())
    } else {
        Err(Error::Invalid("expected a regular file".into()))
    }
}

fn writable(dir: &File, name: &CStr, meta: &Metadata) -> io::Result<()> {
    // Rename would ignore the destination's write bits, and root can bypass them.
    if meta.mode() & 0o222 == 0 {
        return Err(io::Error::from(ErrorKind::PermissionDenied));
    }
    last_error(unsafe {
        libc::faccessat(
            dir.as_raw_fd(),
            name.as_ptr(),
            libc::W_OK,
            libc::AT_EACCESS | libc::AT_SYMLINK_NOFOLLOW,
        )
    })
}

fn id(meta: &Metadata) -> (u64, u64) {
    (meta.dev(), meta.ino())
}

fn version(meta: &Metadata) -> impl PartialEq + use<> {
    (
        id(meta),
        meta.mode(),
        meta.len(),
        (meta.mtime(), meta.mtime_nsec()),
        (meta.ctime(), meta.ctime_nsec()),
    )
}

fn unchanged(dir: &File, name: &CStr, before: Option<&Metadata>) -> Result<(), Error> {
    if metadata(dir, name)?.as_ref().map(version) == before.map(version) {
        Ok(())
    } else {
        Err(Error::Conflict)
    }
}

fn bytes(dir: &File, name: &CStr, before: &Metadata) -> Result<Vec<u8>, Error> {
    regular(before)?;
    let file = match open_at(dir, name, libc::O_RDONLY | libc::O_NONBLOCK, 0) {
        Ok(file) => file,
        Err(err) if matches!(err.raw_os_error(), Some(libc::ENOENT | libc::ELOOP)) => {
            return Err(Error::Conflict);
        }
        Err(err) => return Err(err.into()),
    };
    if version(&file.metadata()?) != version(before) {
        return Err(Error::Conflict);
    }
    let mut data = Vec::new();
    (&file).take(LIMIT + 1).read_to_end(&mut data)?;
    if version(&file.metadata()?) != version(before) {
        return Err(Error::Conflict);
    }
    unchanged(dir, name, Some(before))?;
    Ok(data)
}

fn split(path: &Path) -> Result<(&Path, CString), Error> {
    match (path.parent(), path.file_name()) {
        (Some(parent), Some(file)) => Ok((parent, name(file)?)),
        _ => Err(Error::Invalid("invalid configuration path".into())),
    }
}

pub(super) fn read(path: &Path) -> Result<Option<String>, Error> {
    let (parent, file) = split(path)?;
    let Some(dir) = directory(parent, false)? else {
        return Ok(None);
    };
    let Some(meta) = metadata(&dir, &file)? else {
        return Ok(None);
    };
    let data = bytes(&dir, &file, &meta)?;
    if data.len() as u64 > LIMIT {
        return Err(Error::TooLarge);
    }
    String::from_utf8(data)
        .map(Some)
        .map_err(|_| Error::Invalid("configuration is not UTF-8".into()))
}

struct Temp<'a> {
    dir: &'a File,
    name: CString,
    inode: Option<(u64, u64)>,
}

impl<'a> Temp<'a> {
    fn prepare(
        dir: &'a File,
        data: &[u8],
        write: &mut impl FnMut(&mut File, &[u8]) -> io::Result<()>,
    ) -> Result<Self, Error> {
        static SEQUENCE: AtomicU64 = AtomicU64::new(0);
        for _ in 0..128 {
            let name = CString::new(format!(
                ".orbit-settings.{}.{}",
                std::process::id(),
                SEQUENCE.fetch_add(1, Ordering::Relaxed)
            ))
            .unwrap();
            let mut file = match open_at(
                dir,
                &name,
                libc::O_WRONLY | libc::O_CREAT | libc::O_EXCL,
                0o600,
            ) {
                Ok(file) => file,
                Err(err) if err.kind() == ErrorKind::AlreadyExists => continue,
                Err(err) => return Err(err.into()),
            };
            let mut temp = Self {
                dir,
                name,
                inode: None,
            };
            temp.inode = Some(id(&file.metadata()?));
            last_error(unsafe { libc::fchmod(file.as_raw_fd(), 0o600) })?;
            write(&mut file, data)?;
            file.sync_all()?;
            return Ok(temp);
        }
        Err(io::Error::from(ErrorKind::AlreadyExists).into())
    }

    fn check_at(&self, name: &CStr, inode: Option<(u64, u64)>) -> Result<(), Error> {
        if metadata(self.dir, name)?.as_ref().map(id) == inode {
            Ok(())
        } else {
            Err(Error::Conflict)
        }
    }

    fn rename(&self, from: &CStr, to: &CStr, flags: libc::c_uint) -> Result<(), Error> {
        let fd = self.dir.as_raw_fd();
        match last_error(unsafe { libc::renameat2(fd, from.as_ptr(), fd, to.as_ptr(), flags) }) {
            Err(err) if matches!(err.kind(), ErrorKind::AlreadyExists | ErrorKind::NotFound) => {
                Err(Error::Conflict)
            }
            result => Ok(result?),
        }
    }

    fn unlink(&self, name: &CStr) -> io::Result<()> {
        last_error(unsafe { libc::unlinkat(self.dir.as_raw_fd(), name.as_ptr(), 0) })
    }

    fn publish_backup(
        &mut self,
        destination: &CStr,
        previous: Option<&Metadata>,
        install_config: impl FnOnce() -> Result<(), Error>,
    ) -> Result<(), Error> {
        let new_inode = self.inode;
        let flags = if previous.is_some() {
            libc::RENAME_EXCHANGE
        } else {
            libc::RENAME_NOREPLACE
        };
        self.check_at(&self.name, new_inode)?;
        self.rename(&self.name, destination, flags)?;
        // Keep the older backup at the temporary name until the new config
        // is installed. A failed config rename must not discard that copy.
        self.inode = previous.map(id);
        let result = (|| {
            self.check_at(&self.name, self.inode)?;
            self.dir.sync_all()?;
            self.check_at(destination, new_inode)?;
            install_config()
        })();
        if let Err(err) = result {
            let rollback = (|| {
                self.check_at(destination, new_inode)?;
                if previous.is_some() {
                    self.check_at(&self.name, self.inode)?;
                    self.rename(&self.name, destination, flags)?;
                    self.inode = new_inode;
                } else {
                    self.unlink(destination)?;
                }
                Ok(())
            })();
            if let Err(rollback_err) = rollback {
                // Leave the displaced backup available for recovery if an
                // outside writer made safe restoration impossible.
                self.inode = None;
                return Err(rollback_err);
            }
            self.dir.sync_all()?;
            return Err(err);
        }
        Ok(())
    }
}

impl Drop for Temp<'_> {
    fn drop(&mut self) {
        if self.inode.is_some() && self.check_at(&self.name, self.inode).is_ok() {
            let _ = self.unlink(&self.name);
        }
    }
}

pub(super) fn commit(path: &Path, expected: Option<&str>, text: &str) -> Result<(), Error> {
    commit_with(path, expected, text, File::write_all)
}

fn commit_with(
    path: &Path,
    expected: Option<&str>,
    text: &str,
    mut write: impl FnMut(&mut File, &[u8]) -> io::Result<()>,
) -> Result<(), Error> {
    if text.len() as u64 > LIMIT {
        return Err(Error::TooLarge);
    }
    let (parent, file) = split(path)?;
    let mut backup_name = file.as_bytes().to_vec();
    backup_name.extend(b".bak");
    let backup_name = CString::new(backup_name).unwrap();
    let dir = syncable(&directory(parent, expected.is_none())?.ok_or(Error::Conflict)?)?;

    // Keep a single lock across both renames without creating a lockfile that
    // could itself be replaced. The file descriptor releases it on every exit.
    loop {
        match last_error(unsafe { libc::flock(dir.as_raw_fd(), libc::LOCK_EX | libc::LOCK_NB) }) {
            Err(err) if err.kind() == ErrorKind::Interrupted => continue,
            Err(err) if err.kind() == ErrorKind::WouldBlock => return Err(Error::Conflict),
            result => result?,
        }
        break;
    }
    let before = metadata(&dir, &file)?;
    let previous = match (expected, &before) {
        (Some(expected), Some(meta)) => {
            let data = bytes(&dir, &file, meta)?;
            if data.len() as u64 > LIMIT || data != expected.as_bytes() {
                return Err(Error::Conflict);
            }
            writable(&dir, &file, meta)?;
            Some(data)
        }
        (None, None) => None,
        _ => return Err(Error::Conflict),
    };
    let old_backup = metadata(&dir, &backup_name)?;
    if let Some(meta) = &old_backup {
        regular(meta)?;
        writable(&dir, &backup_name, meta)?;
    }
    writable(&dir, c".", &dir.metadata()?)?;
    let mut config = Temp::prepare(&dir, text.as_bytes(), &mut write)?;
    let mut backup = previous
        .as_deref()
        .map(|data| Temp::prepare(&dir, data, &mut write))
        .transpose()?;

    // The lock covers Orbit writers. Writers that ignore it can still race
    // the final rename, so check both the directory and file as late as possible.
    let recheck_config = || {
        let current_dir = directory(parent, false)?.ok_or(Error::Conflict)?;
        if id(&current_dir.metadata()?) != id(&dir.metadata()?) {
            return Err(Error::Conflict);
        }
        unchanged(&dir, &file, before.as_ref())
    };
    recheck_config()?;
    unchanged(&dir, &backup_name, old_backup.as_ref())?;
    let install = |config: &mut Temp<'_>| {
        config.check_at(&config.name, config.inode)?;
        let flags = if before.is_none() {
            libc::RENAME_NOREPLACE
        } else {
            0
        };
        config.rename(&config.name, &file, flags)?;
        config.inode = None;
        Ok(())
    };

    if let Some(backup) = &mut backup {
        backup.publish_backup(&backup_name, old_backup.as_ref(), || {
            recheck_config()?;
            install(&mut config)
        })?;
    } else {
        install(&mut config)?;
    }
    drop(backup);
    dir.sync_all().map_err(Error::Committed)
}

#[cfg(test)]
mod tests {
    use super::super::tests::TempDir;
    use super::*;
    use std::fs;

    #[test]
    fn partial_backup_write_does_not_replace_either_file_or_leave_a_temp() {
        let scratch = TempDir::new();
        let path = scratch.0.join("config.toml");
        let backup = scratch.0.join("config.toml.bak");
        fs::write(&path, "current").unwrap();
        fs::write(&backup, "previous").unwrap();
        let mut calls = 0;
        let err = commit_with(&path, Some("current"), "new", |file, data| {
            calls += 1;
            if calls == 2 {
                file.write_all(&data[..1])?;
                Err(io::Error::from_raw_os_error(libc::ENOSPC))
            } else {
                file.write_all(data)
            }
        });
        assert!(matches!(err, Err(Error::Io(err)) if err.raw_os_error() == Some(libc::ENOSPC)));
        assert_eq!(fs::read(&path).unwrap(), b"current");
        assert_eq!(fs::read(&backup).unwrap(), b"previous");
        assert_eq!(fs::read_dir(&scratch.0).unwrap().count(), 2);
    }

    #[test]
    fn edit_during_temp_write_conflicts_without_refreshing_the_backup() {
        let scratch = TempDir::new();
        let path = scratch.0.join("config.toml");
        let backup = scratch.0.join("config.toml.bak");
        fs::write(&path, "current").unwrap();
        fs::write(&backup, "previous").unwrap();
        let err = commit_with(&path, Some("current"), "new", |file, data| {
            fs::write(&path, "external change")?;
            file.write_all(data)
        });
        assert!(matches!(err, Err(Error::Conflict)));
        assert_eq!(fs::read(&path).unwrap(), b"external change");
        assert_eq!(fs::read(&backup).unwrap(), b"previous");
        assert_eq!(fs::read_dir(&scratch.0).unwrap().count(), 2);
    }

    #[test]
    fn failed_config_install_restores_existing_backup() {
        let scratch = TempDir::new();
        let path = scratch.0.join("config.toml.bak");
        fs::write(&path, "previous").unwrap();
        let dir = File::open(&scratch.0).unwrap();
        let mut temp = Temp::prepare(&dir, b"current", &mut File::write_all).unwrap();
        let old = fs::metadata(&path).unwrap();
        let err = temp.publish_backup(c"config.toml.bak", Some(&old), || {
            assert_eq!(fs::read(&path).unwrap(), b"current");
            Err(io::Error::from_raw_os_error(libc::ENOSPC).into())
        });
        assert!(matches!(err, Err(Error::Io(err)) if err.raw_os_error() == Some(libc::ENOSPC)));
        assert_eq!(fs::read(&path).unwrap(), b"previous");
        drop(temp);
        assert_eq!(fs::read_dir(&scratch.0).unwrap().count(), 1);
    }

    #[test]
    fn occupied_directory_lock_conflicts_without_writing() {
        let scratch = TempDir::new();
        let path = scratch.0.join("config.toml");
        let lock = File::open(&scratch.0).unwrap();
        last_error(unsafe { libc::flock(lock.as_raw_fd(), libc::LOCK_EX | libc::LOCK_NB) })
            .unwrap();
        assert!(matches!(commit(&path, None, "new"), Err(Error::Conflict)));
        assert_eq!(fs::read_dir(&scratch.0).unwrap().count(), 0);

        drop(lock);
        commit(&path, None, "new").unwrap();
        assert_eq!(fs::read(&path).unwrap(), b"new");
    }
}
