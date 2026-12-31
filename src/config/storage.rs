//! Edits are relative to one validated snapshot. Saving never reloads the overlay.
mod disk;
#[cfg(test)]
mod editing;
#[cfg(test)]
mod tests;

use super::settings::{self, Group, Kind, Setting};
use super::{LIMIT, config_path, parse};
use std::collections::BTreeMap;
use std::ffi::OsString;
use std::io;
use std::path::PathBuf;
use toml_edit::{Document, Value};

#[derive(Debug)]
pub(crate) enum Error {
    Io(io::Error),
    Conflict,
    TooLarge,
    Invalid(String),
    // The new file is visible, but directory synchronization failed. Retrying
    // the same save could replace the last good backup with the new file.
    Committed(io::Error),
}

impl std::fmt::Display for Error {
    fn fmt(&self, f: &mut std::fmt::Formatter<'_>) -> std::fmt::Result {
        match self {
            Self::Io(e) => write!(f, "Could not access settings: {e}"),
            Self::Conflict => f.write_str("Settings changed on disk. Reload before saving."),
            Self::TooLarge => f.write_str("Settings exceed 64 KiB"),
            Self::Invalid(message) => f.write_str(message),
            Self::Committed(e) => write!(f, "Settings saved, but directory sync failed: {e}"),
        }
    }
}

impl From<io::Error> for Error {
    fn from(error: io::Error) -> Self {
        Self::Io(error)
    }
}

fn setting(key: &str) -> Result<&'static Setting, Error> {
    if !key.contains('-')
        && let Some(item) = settings::find(&key.replace('_', "-"))
    {
        return Ok(item);
    }
    Err(Error::Invalid("Unknown setting".into()))
}

fn document(text: String) -> Result<Document<String>, Error> {
    if text.len() as u64 > LIMIT {
        return Err(Error::TooLarge);
    }
    // Only report locations, never the parser's source excerpts or unknown keys.
    let line = |offset: usize| {
        text.as_bytes()[..offset.min(text.len())]
            .iter()
            .filter(|&&b| b == b'\n')
            .count()
            + 1
    };
    let doc = Document::parse(text.clone()).map_err(|e| {
        let n = line(e.span().map_or(0, |r| r.start));
        Error::Invalid(format!("Invalid TOML near line {n}"))
    })?;
    for (key, item) in doc.iter() {
        if setting(key).is_err() || !item.is_value() {
            let n = line(
                doc.as_table()
                    .key(key)
                    .and_then(|k| k.span())
                    .map_or(0, |r| r.start),
            );
            return Err(Error::Invalid(format!("Unsupported setting near line {n}")));
        }
    }
    let options = parse(&text).map_err(Error::Invalid)?;
    let args = std::iter::once("orbit".into())
        .chain(options.into_values())
        .collect();
    crate::ffi::check_reload(args).map_err(Error::Invalid)?;
    Ok(doc)
}

pub(crate) struct Draft {
    path: PathBuf,
    saved: Option<Document<String>>,
    // Absent = untouched, None = remove the key and inherit its default.
    edits: BTreeMap<String, Option<Value>>,
}

impl Draft {
    pub fn open_user(xdg: Option<OsString>, home: Option<OsString>) -> Result<Self, Error> {
        let path = config_path(xdg, home)
            .ok_or_else(|| Error::Invalid("No absolute configuration directory".into()))?;
        Self::open(path)
    }

    fn open(path: PathBuf) -> Result<Self, Error> {
        let saved = disk::read(&path)?.map(document).transpose()?;
        Ok(Self {
            path,
            saved,
            edits: BTreeMap::new(),
        })
    }

    pub fn reload(&mut self) -> Result<(), Error> {
        *self = Self::open(self.path.clone())?;
        Ok(())
    }

    pub(crate) fn original(&self, key: &str) -> Option<&Value> {
        self.saved.as_ref()?.as_table().get(key)?.as_value()
    }

    pub(crate) fn changed(&self, key: &str) -> bool {
        self.edits.contains_key(key)
    }

    pub(crate) fn can_retry(&self) -> bool {
        !self.is_dirty()
            && self.saved.as_ref().is_some_and(
                |saved| matches!(disk::read(&self.path), Ok(Some(text)) if text == saved.raw()),
            )
    }

    pub(crate) fn saved_fingerprint(&self) -> Option<crate::ffi::SnapshotFingerprint> {
        if self.is_dirty() {
            return None;
        }
        let saved = self.saved.as_ref()?;
        Some(crate::ffi::snapshot_fingerprint(saved.raw().as_bytes()))
    }

    pub fn get(&self, key: &str) -> Option<&Value> {
        self.edits
            .get(key)
            .map_or_else(|| self.original(key), Option::as_ref)
    }

    pub fn is_dirty(&self) -> bool {
        !self.edits.is_empty()
    }

    pub fn discard(&mut self) {
        self.edits.clear();
    }

    pub fn set(&mut self, key: &str, value: Value) -> Result<(), Error> {
        let item = setting(key)?;
        // Construct fresh scalars: do not accept TOML comments or additional
        // assignments in decorations supplied by the caller.
        let old = self.original(key);
        let invalid = || Error::Invalid(format!("Invalid value for {key}"));
        let (new, unchanged) = match item.kind {
            Kind::Bool => {
                let b = value.as_bool().ok_or_else(invalid)?;
                (Value::from(b), old.and_then(Value::as_bool) == Some(b))
            }
            Kind::Range(..) | Kind::Numbers(..) => {
                let n = value.as_integer().ok_or_else(invalid)?;
                (Value::from(n), old.and_then(Value::as_integer) == Some(n))
            }
            Kind::Text(..) => {
                let s = value
                    .as_str()
                    .filter(|s| !s.contains('\0'))
                    .ok_or_else(invalid)?;
                (Value::from(s), old.and_then(Value::as_str) == Some(s))
            }
        };
        if unchanged {
            self.edits.remove(key);
        } else {
            self.edits.insert(key.to_owned(), Some(new));
        }
        Ok(())
    }

    fn remove(&mut self, key: &str) {
        if self.original(key).is_some() {
            self.edits.insert(key.to_owned(), None);
        } else {
            self.edits.remove(key);
        }
    }

    pub fn reset(&mut self, key: &str) -> Result<(), Error> {
        setting(key)?;
        self.remove(key);
        Ok(())
    }

    pub fn reset_group(&mut self, group: Group) {
        for item in settings::all().filter(|s| s.group == group) {
            self.remove(&item.name().replace('-', "_"));
        }
    }

    pub fn reset_all(&mut self) {
        self.discard();
        if let Some(doc) = &self.saved {
            self.edits
                .extend(doc.iter().map(|(key, _)| (key.to_owned(), None)));
        }
    }

    pub fn text(&self) -> String {
        // Splice only parser-provided spans. Re-serializing the entire document
        // would normalize line endings and drop comments on removed keys.
        let raw = self.saved.as_ref().map_or("", Document::raw);
        let mut text = String::with_capacity(raw.len());
        let mut cursor = 0;
        if let Some(doc) = &self.saved {
            for (key, item) in doc.iter() {
                let Some(edit) = self.edits.get(key) else {
                    continue;
                };
                let span = item.span().expect("parsed scalar");
                if let Some(value) = edit {
                    text.push_str(&raw[cursor..span.start]);
                    text.push_str(&value.to_string());
                    cursor = span.end;
                } else {
                    let start = doc.as_table().key(key).unwrap().span().unwrap().start;
                    let before = raw[cursor..start].trim_end_matches([' ', '\t']);
                    text.push_str(before);
                    let suffix = raw[span.end..].trim_start_matches([' ', '\t']);
                    // Keep inline comments on their own line. Otherwise consume
                    // the old newline so repeated add/reset cycles do not grow the file.
                    let rest = suffix
                        .strip_prefix("\r\n")
                        .or_else(|| suffix.strip_prefix('\n'))
                        .unwrap_or(suffix);
                    cursor = raw.len() - rest.len();
                }
            }
        }
        text.push_str(&raw[cursor..]);
        let newline = if raw.contains("\r\n") { "\r\n" } else { "\n" };
        for (key, edit) in &self.edits {
            if let Some(value) = edit
                && self.original(key).is_none()
            {
                if !text.is_empty() && !text.ends_with('\n') {
                    text.push_str(newline);
                }
                text.push_str(&format!("{key} = {value}{newline}"));
            }
        }
        text
    }

    pub(crate) fn review_valid(&self) -> bool {
        document(self.text()).is_ok()
    }

    pub fn save(&mut self) -> Result<(), Error> {
        if !self.is_dirty() {
            return Ok(());
        }
        let next = document(self.text())?;
        let result = disk::commit(
            &self.path,
            self.saved.as_ref().map(Document::raw),
            next.raw(),
        );
        if matches!(result, Ok(()) | Err(Error::Committed(_))) {
            self.saved = Some(next);
            self.discard();
        }
        result
    }
}
