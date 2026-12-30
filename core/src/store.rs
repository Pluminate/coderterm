//! Shared helpers for file-backed JSON stores and C-string ownership across the ABI.

use std::ffi::{c_char, CStr, CString};
use std::path::PathBuf;

/// The user's home folder. Windows usually has no HOME, only USERPROFILE.
pub fn home_dir() -> PathBuf {
    let var = |k: &str| std::env::var_os(k).filter(|v| !v.is_empty());
    var("HOME")
        .or_else(|| if cfg!(windows) { var("USERPROFILE") } else { None })
        .map(PathBuf::from)
        .unwrap_or_else(|| PathBuf::from("."))
}

/// Directory holding settings.json / session.json.
/// `TP_DATA_DIR` overrides (used by tests). Otherwise reuse the Electron app's folder when it
/// already holds data, so existing settings and sessions carry over.
pub fn data_dir() -> PathBuf {
    if let Ok(d) = std::env::var("TP_DATA_DIR") {
        if !d.is_empty() { return PathBuf::from(d); }
    }
    let home = home_dir();
    let base = if cfg!(target_os = "macos") {
        home.join("Library/Application Support")
    } else {
        std::env::var("XDG_CONFIG_HOME").map(PathBuf::from).unwrap_or_else(|_| home.join(".config"))
    };
    for name in ["PlumTerm", "TerminalPro", "terminal"] {
        let p = base.join(name);
        if has_data(&p) { return p; }
    }
    let dir = base.join("PlumTerm");
    // Windows builds up to 1.2.1 saved relative to the working folder, which the Start menu
    // shortcut sets to the install folder.
    if cfg!(windows) {
        if let Some(app) = std::env::current_exe().ok().as_deref().and_then(std::path::Path::parent) {
            copy_data(&app.join(".config/PlumTerm"), &dir);
        }
    }
    dir
}

const DATA_FILES: [&str; 2] = ["settings.json", "session.json"];

fn has_data(dir: &std::path::Path) -> bool {
    DATA_FILES.iter().any(|f| dir.join(f).exists())
}

/// Copies the settings and session from `old`, leaving the originals in place.
fn copy_data(old: &std::path::Path, new: &std::path::Path) {
    if !has_data(old) || std::fs::create_dir_all(new).is_err() { return; }
    for f in DATA_FILES {
        if old.join(f).exists() { let _ = std::fs::copy(old.join(f), new.join(f)); }
    }
}

/// Write via temp file + rename so a crash never leaves a half-written file.
pub fn atomic_write(path: &std::path::Path, contents: &str) -> std::io::Result<()> {
    if let Some(parent) = path.parent() { std::fs::create_dir_all(parent)?; }
    let tmp = path.with_extension("json.tmp");
    std::fs::write(&tmp, contents)?;
    std::fs::rename(&tmp, path)
}

pub fn cstr(p: *const c_char) -> String {
    if p.is_null() { return String::new(); }
    unsafe { CStr::from_ptr(p) }.to_string_lossy().into_owned()
}

/// Hand a string to the host; free with `tp_string_free`.
pub fn to_c(s: String) -> *mut c_char {
    CString::new(s.replace('\0', "")).unwrap().into_raw()
}

#[no_mangle]
pub extern "C" fn tp_string_free(p: *mut c_char) {
    if !p.is_null() { unsafe { drop(CString::from_raw(p)); } }
}

#[cfg(test)]
pub fn test_dir(tag: &str) -> PathBuf {
    let d = std::env::temp_dir().join(format!("tp-test-{}-{}", tag, std::process::id()));
    let _ = std::fs::remove_dir_all(&d);
    std::fs::create_dir_all(&d).unwrap();
    d
}

#[cfg(test)]
mod tests {
    use super::*;

    #[test]
    fn copy_data_carries_old_files_over_and_keeps_them() {
        let d = test_dir("store-copy");
        let (old, new) = (d.join("old"), d.join("new"));
        copy_data(&old, &new);
        assert!(!new.exists());
        std::fs::create_dir_all(&old).unwrap();
        std::fs::write(old.join("settings.json"), "{}").unwrap();
        copy_data(&old, &new);
        assert!(has_data(&new) && has_data(&old));
    }
}
