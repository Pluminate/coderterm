//! Terminal engine, part of CoderTerm: change it only from the CoderTerm repository.
//! Pseudo-terminal sessions. Output is pushed to the host through a C callback
//! invoked from a reader thread; the host must marshal it onto its own thread.

use portable_pty::{native_pty_system, Child, CommandBuilder, MasterPty, PtySize};
use std::collections::HashMap;
use std::ffi::{c_char, c_void, CStr, CString};
use std::io::{Read, Write};
use std::sync::atomic::{AtomicU64, Ordering};
use std::sync::{Mutex, OnceLock};

pub type DataCb = extern "C" fn(user: *mut c_void, id: u64, data: *const u8, len: usize);
pub type ExitCb = extern "C" fn(user: *mut c_void, id: u64);

struct Session {
    master: Box<dyn MasterPty + Send>,
    writer: Box<dyn Write + Send>,
    child: Box<dyn Child + Send + Sync>,
}

static NEXT_ID: AtomicU64 = AtomicU64::new(1);
fn sessions() -> &'static Mutex<HashMap<u64, Session>> {
    static S: OnceLock<Mutex<HashMap<u64, Session>>> = OnceLock::new();
    S.get_or_init(|| Mutex::new(HashMap::new()))
}

// Raw pointer made Send so the reader thread can hand it back to the host untouched.
struct User(*mut c_void);
unsafe impl Send for User {}

static SHELL_OVERRIDE: OnceLock<String> = OnceLock::new();

/// Run this shell instead of the detected one. Set once by the host, before the first spawn.
pub fn set_shell(path: &str) {
    let _ = SHELL_OVERRIDE.set(path.into());
}

fn default_shell() -> String {
    if let Some(shell) = SHELL_OVERRIDE.get() {
        return shell.clone();
    }
    if let Ok(shell) = std::env::var("SHELL") {
        if !shell.is_empty() {
            return shell;
        }
    }
    #[cfg(windows)]
    {
        for cand in [r"C:\msys64\usr\bin\zsh.exe"] {
            if std::path::Path::new(cand).exists() {
                return cand.into();
            }
        }
        return "powershell.exe".into();
    }
    #[cfg(not(windows))]
    {
        "/bin/sh".into()
    }
}

fn is_posix_shell(shell: &str) -> bool {
    let name = std::path::Path::new(shell)
        .file_name()
        .and_then(|s| s.to_str())
        .unwrap_or("")
        .to_ascii_lowercase();
    matches!(name.as_str(), "zsh" | "zsh.exe" | "bash" | "bash.exe" | "sh" | "sh.exe")
}

fn normalize_cwd(cwd: &str) -> String {
    #[cfg(windows)]
    {
        let mut p = cwd.trim().to_string();
        let bytes = p.as_bytes();
        if bytes.len() >= 3 && bytes[0] == b'/' && bytes[1].is_ascii_alphabetic() && bytes[2] == b':' {
            p = p[1..].to_string();
        } else if bytes.len() >= 2 && bytes[0] == b'/' && bytes[1].is_ascii_alphabetic() && (bytes.len() == 2 || bytes[2] == b'/') {
            let drive = (bytes[1] as char).to_ascii_uppercase();
            let rest = if bytes.len() > 2 { &p[2..] } else { "/" };
            p = format!("{drive}:{rest}");
        } else if p.starts_with("/home/") {
            p = format!("C:/msys64{p}");
        }
        if !p.is_empty() && std::path::Path::new(&p).exists() {
            return p;
        }
        if let Ok(up) = std::env::var("USERPROFILE") {
            if !up.is_empty() && std::path::Path::new(&up).exists() {
                return up;
            }
        }
    }
    cwd.to_string()
}

static TERM_PROGRAM: OnceLock<String> = OnceLock::new();

/// The name shells see in TERM_PROGRAM. Set once by the host, before the first spawn.
pub fn set_term_program(name: &str) {
    let _ = TERM_PROGRAM.set(name.into());
}

fn term_program() -> &'static str {
    TERM_PROGRAM.get().map(String::as_str).unwrap_or("xterm")
}

/// Process id leading the session's foreground job, when that is not the shell itself.
#[cfg(unix)]
pub fn foreground_pid(id: u64) -> Option<u32> {
    let sessions = sessions().lock().unwrap();
    let s = sessions.get(&id)?;
    let pgid = s.master.process_group_leader()?;
    if pgid <= 0 || Some(pgid as u32) == s.child.process_id() { return None; }
    Some(pgid as u32)
}

fn to_c(s: String) -> *mut c_char {
    CString::new(s).map(CString::into_raw).unwrap_or(std::ptr::null_mut())
}

#[no_mangle]
pub unsafe extern "C" fn te_string_free(s: *mut c_char) {
    if !s.is_null() { drop(CString::from_raw(s)); }
}

#[no_mangle]
pub unsafe extern "C" fn te_set_shell(path: *const c_char) {
    if let Some(p) = cstr(path) { set_shell(p) }
}

#[no_mangle]
pub unsafe extern "C" fn te_set_term_program(name: *const c_char) {
    if let Some(n) = cstr(name) { set_term_program(n) }
}

/// What belongs to whoever started the app, not to a new terminal. A program that captures output turns
/// colors off, and every tab would stay monochrome; a shell profile can still set these for itself.
fn drop_launcher_env(cmd: &mut CommandBuilder, from_agent: bool) {
    for name in ["NO_COLOR", "FORCE_COLOR"] {
        cmd.env_remove(name);
    }
    // Started by an agent (an installer run by Claude, say): its tabs are not part of that session,
    // and its pagers are switched off.
    if from_agent {
        for name in ["CLAUDECODE", "CLAUDE_CODE_ENTRYPOINT", "CLAUDE_CODE_SESSION_ID", "CLAUDE_CODE_CHILD_SESSION",
                     "CLAUDE_CODE_SESSION_ATTENDED", "CLAUDE_CODE_MESSAGING_SOCKET", "CLAUDE_CODE_MESSAGING_TOKEN",
                     "CLAUDE_CODE_BRIDGE_SESSION_ID", "CLAUDE_PID", "PAGER", "GIT_PAGER"] {
            cmd.env_remove(name);
        }
    }
}

// Read before your own .zshenv, which it then loads; completion is set up at the first prompt, and only if
// your files left it off.
const ZSHENV: &str = r#"# Written by CoderTerm. Adds Tab completion when your own zsh files set none up.
if [[ -n "${PL_ZDOTDIR-}" ]]; then export ZDOTDIR="$PL_ZDOTDIR"; else unset ZDOTDIR; fi
unset PL_ZDOTDIR
[[ -f "${ZDOTDIR:-$HOME}/.zshenv" ]] && source "${ZDOTDIR:-$HOME}/.zshenv"
if [[ -o interactive ]]; then
  _coderterm_complete() {
    precmd_functions=(${precmd_functions:#_coderterm_complete})
    (( $+functions[compdef] )) && return
    autoload -Uz compinit && compinit -i -d "$HOME/.cache/coderterm/zcompdump" || return
    zstyle ':completion:*' menu select
    zstyle ':completion:*' matcher-list 'm:{a-z}={A-Za-z}'
  }
  precmd_functions+=(_coderterm_complete)
fi
"#;

// Tab shows a menu, as in zsh, unless you bound it yourself.
const PSREADLINE_TAB: &str = "try { if ((Get-PSReadLineKeyHandler -Bound | Where-Object Key -eq 'Tab').Function \
    -eq 'TabCompleteNext') { Set-PSReadLineKeyHandler -Key Tab -Function MenuComplete } } catch {}";

fn add_completion(cmd: &mut CommandBuilder, shell: &str) {
    let name = std::path::Path::new(shell).file_stem().and_then(|s| s.to_str()).unwrap_or("").to_ascii_lowercase();
    if name == "powershell" || name == "pwsh" {
        cmd.args(["-NoExit", "-Command", PSREADLINE_TAB]);
    } else if name == "zsh" && !cfg!(windows) {
        // In your home, not in a shared temporary folder where someone else could put a file first.
        let Some(home) = std::env::var_os("HOME") else { return };
        let dir = std::path::Path::new(&home).join(".cache/coderterm/zsh");
        if std::fs::create_dir_all(&dir).and_then(|_| std::fs::write(dir.join(".zshenv"), ZSHENV)).is_err() {
            return;
        }
        if let Some(own) = std::env::var_os("ZDOTDIR") {
            cmd.env("PL_ZDOTDIR", own);
        }
        cmd.env("ZDOTDIR", dir);
    }
}

pub fn spawn(cwd: &str, cols: u16, rows: u16, on_data: DataCb, on_exit: ExitCb, user: *mut c_void) -> Option<u64> {
    let pair = native_pty_system()
        .openpty(PtySize { rows: rows.max(1), cols: cols.max(1), pixel_width: 0, pixel_height: 0 })
        .ok()?;
    let shell = default_shell();
    let posix = is_posix_shell(&shell);
    let mut cmd = CommandBuilder::new(&shell);
    if !cfg!(windows) {
        cmd.arg("-l"); // login shell: macOS/Linux GUI-launched apps otherwise miss the user's PATH
    }
    if cfg!(windows) && posix {
        // Avoid `-l` on Windows (MSYS2 /etc/profile adds ~2s of fork overhead on every new tab).
        // Instead, preserve the inherited Windows PATH and ensure the shell's bin dir is included.
        if let Some(bin_dir) = std::path::Path::new(&shell).parent().and_then(|p| p.to_str()) {
            let (path_key, cur_path) = std::env::vars()
                .find(|(k, _)| k.eq_ignore_ascii_case("PATH"))
                .unwrap_or_else(|| ("PATH".into(), String::new()));
            let has_bin = cur_path.split(';').any(|p| p.eq_ignore_ascii_case(bin_dir));
            if !has_bin {
                let new_path = if cur_path.is_empty() {
                    bin_dir.to_string()
                } else {
                    format!("{bin_dir};{cur_path}")
                };
                cmd.env(path_key, new_path);
            }
        }
        if std::env::var_os("MSYSTEM").is_none() {
            cmd.env("MSYSTEM", "MSYS");
        }
        if std::env::var_os("LANG").is_none() {
            cmd.env("LANG", "en_US.UTF-8");
        }
        cmd.env("CHERE_INVOKING", "1");
    }
    cmd.cwd(normalize_cwd(cwd));
    cmd.env("TERM", "xterm-256color");
    cmd.env("COLORTERM", "truecolor");
    // Launched from another terminal, we inherit its identity; macOS would then run Terminal.app's
    // session restore in every pane ("Restored session: ...", "rm: ... .session: No such file").
    cmd.env("TERM_PROGRAM", term_program());
    cmd.env_remove("TERM_PROGRAM_VERSION");
    cmd.env_remove("TERM_SESSION_ID");
    drop_launcher_env(&mut cmd, std::env::var_os("CLAUDECODE").is_some());
    if std::env::var_os("PL_TERM_COMPLETION").is_some() {
        cmd.env_remove("PL_TERM_COMPLETION");
        add_completion(&mut cmd, &shell);
    }
    let child = pair.slave.spawn_command(cmd).ok()?;
    drop(pair.slave);
    let mut reader = pair.master.try_clone_reader().ok()?;
    let writer = pair.master.take_writer().ok()?;
    let id = NEXT_ID.fetch_add(1, Ordering::Relaxed);
    sessions().lock().unwrap().insert(id, Session { master: pair.master, writer, child });

    let user = User(user);
    std::thread::spawn(move || {
        let user = user;
        let mut buf = [0u8; 16 * 1024];
        loop {
            match reader.read(&mut buf) {
                Ok(0) | Err(_) => break,
                Ok(n) => on_data(user.0, id, buf.as_ptr(), n),
            }
        }
        on_exit(user.0, id);
    });
    Some(id)
}

pub fn write(id: u64, data: &[u8]) {
    if let Some(s) = sessions().lock().unwrap().get_mut(&id) {
        let _ = s.writer.write_all(data).and_then(|_| s.writer.flush());
    }
}

pub fn resize(id: u64, cols: u16, rows: u16) {
    if let Some(s) = sessions().lock().unwrap().get(&id) {
        let _ = s.master.resize(PtySize { rows: rows.max(1), cols: cols.max(1), pixel_width: 0, pixel_height: 0 });
    }
}

/// Current working directory of the session's shell (None if unknown).
pub fn cwd(id: u64) -> Option<String> {
    let pid = sessions().lock().unwrap().get(&id)?.child.process_id()?;
    process_cwd(pid)
}

/// True if a foreground child process is running in the PTY (shell is not the foreground process group).
#[cfg(unix)]
pub fn has_foreground_process(id: u64) -> bool {
    let sessions = sessions().lock().unwrap();
    let Some(s) = sessions.get(&id) else { return false; };
    let Some(shell_pid) = s.child.process_id() else { return false; };
    let Some(fg_pgid) = s.master.process_group_leader() else { return false; };
    fg_pgid > 0 && fg_pgid as u32 != shell_pid
}

#[cfg(windows)]
pub fn has_foreground_process(id: u64) -> bool {
    let shell_pid = {
        let sessions = sessions().lock().unwrap();
        let Some(s) = sessions.get(&id) else { return false; };
        let Some(pid) = s.child.process_id() else { return false; };
        pid
    };
    has_child_process(shell_pid)
}

#[cfg(all(not(unix), not(windows)))]
pub fn has_foreground_process(_id: u64) -> bool { false }

#[cfg(windows)]
fn has_child_process(parent_pid: u32) -> bool {
    use std::ffi::c_void;
    const TH32CS_SNAPPROCESS: u32 = 0x00000002;
    const INVALID_HANDLE_VALUE: *mut c_void = -1isize as *mut c_void;

    #[repr(C)]
    struct ProcessEntry32W {
        dw_size: u32,
        cnt_usage: u32,
        th32_process_id: u32,
        th32_default_heap_id: usize,
        th32_module_id: u32,
        cnt_threads: u32,
        th32_parent_process_id: u32,
        pc_pri_class_base: i32,
        dw_flags: u32,
        sz_exe_file: [u16; 260],
    }

    extern "system" {
        fn CreateToolhelp32Snapshot(flags: u32, pid: u32) -> *mut c_void;
        fn Process32FirstW(snapshot: *mut c_void, entry: *mut ProcessEntry32W) -> i32;
        fn Process32NextW(snapshot: *mut c_void, entry: *mut ProcessEntry32W) -> i32;
        fn CloseHandle(h: *mut c_void) -> i32;
    }

    unsafe {
        let snap = CreateToolhelp32Snapshot(TH32CS_SNAPPROCESS, 0);
        if snap.is_null() || snap == INVALID_HANDLE_VALUE {
            return false;
        }
        let mut entry: ProcessEntry32W = std::mem::zeroed();
        entry.dw_size = std::mem::size_of::<ProcessEntry32W>() as u32;
        let mut found = false;
        if Process32FirstW(snap, &mut entry) != 0 {
            loop {
                if entry.th32_parent_process_id == parent_pid && entry.th32_process_id != parent_pid {
                    let end = entry.sz_exe_file.iter().position(|&c| c == 0).unwrap_or(entry.sz_exe_file.len());
                    let exe = String::from_utf16_lossy(&entry.sz_exe_file[..end]);
                    if !exe.eq_ignore_ascii_case("conhost.exe") {
                        found = true;
                        break;
                    }
                }
                if Process32NextW(snap, &mut entry) == 0 {
                    break;
                }
            }
        }
        CloseHandle(snap);
        found
    }
}

#[cfg(target_os = "macos")]
pub fn process_argv(pid: u32) -> Option<Vec<String>> {
    let mut mib = [libc::CTL_KERN, libc::KERN_PROCARGS2, pid as libc::c_int];
    let mut size: libc::size_t = 0;
    let null = std::ptr::null_mut();
    if unsafe { libc::sysctl(mib.as_mut_ptr(), 3, null, &mut size, null, 0) } != 0 { return None; }
    let mut buf = vec![0u8; size];
    if unsafe { libc::sysctl(mib.as_mut_ptr(), 3, buf.as_mut_ptr() as *mut c_void, &mut size, null, 0) } != 0 { return None; }
    buf.truncate(size);
    // Layout: argc (i32), executable path, NUL padding, then argc NUL-terminated arguments.
    let argc = i32::from_ne_bytes(buf.get(..4)?.try_into().ok()?);
    let rest = &buf[4..];
    let exec_end = rest.iter().position(|&b| b == 0)?;
    let start = exec_end + rest[exec_end..].iter().position(|&b| b != 0)?;
    Some(rest[start..].split(|&b| b == 0).take(argc.max(0) as usize).map(|a| String::from_utf8_lossy(a).into_owned()).collect())
}

#[cfg(all(unix, not(target_os = "macos")))]
pub fn process_argv(pid: u32) -> Option<Vec<String>> {
    let raw = std::fs::read(format!("/proc/{pid}/cmdline")).ok()?;
    let raw = raw.strip_suffix(&[0]).unwrap_or(&raw);
    Some(raw.split(|&b| b == 0).map(|a| String::from_utf8_lossy(a).into_owned()).collect())
}

#[cfg(target_os = "macos")]
fn process_cwd(pid: u32) -> Option<String> {
    let mut info: libc::proc_vnodepathinfo = unsafe { std::mem::zeroed() };
    let size = std::mem::size_of::<libc::proc_vnodepathinfo>() as libc::c_int;
    let n = unsafe { libc::proc_pidinfo(pid as libc::c_int, libc::PROC_PIDVNODEPATHINFO, 0, &mut info as *mut _ as *mut c_void, size) };
    if n != size { return None; }
    let path = unsafe { CStr::from_ptr(info.pvi_cdir.vip_path.as_ptr() as *const c_char) };
    let s = path.to_string_lossy().into_owned();
    if s.is_empty() { None } else { Some(s) }
}

#[cfg(all(unix, not(target_os = "macos")))]
fn process_cwd(pid: u32) -> Option<String> {
    std::fs::read_link(format!("/proc/{pid}/cwd")).ok().map(|p| p.to_string_lossy().into_owned())
}

#[cfg(windows)]
fn process_cwd(pid: u32) -> Option<String> {
    use std::ffi::c_void;
    const PROCESS_QUERY_INFORMATION: u32 = 0x0400;
    const PROCESS_VM_READ: u32 = 0x0010;

    #[repr(C)]
    struct ProcessBasicInformation {
        reserved1: *mut c_void,
        peb_base_address: *mut c_void,
        reserved2: [*mut c_void; 2],
        unique_process_id: usize,
        reserved3: *mut c_void,
    }

    #[repr(C)]
    struct UnicodeString {
        length: u16,
        maximum_length: u16,
        buffer: *mut u16,
    }

    extern "system" {
        fn OpenProcess(access: u32, inherit: i32, pid: u32) -> *mut c_void;
        fn CloseHandle(h: *mut c_void) -> i32;
        fn ReadProcessMemory(proc: *mut c_void, base: *const c_void, buf: *mut c_void, size: usize, read: *mut usize) -> i32;
        fn NtQueryInformationProcess(proc: *mut c_void, info_class: u32, info: *mut c_void, len: u32, ret_len: *mut u32) -> i32;
    }

    unsafe {
        let h = OpenProcess(PROCESS_QUERY_INFORMATION | PROCESS_VM_READ, 0, pid);
        if h.is_null() {
            return None;
        }
        struct Guard(*mut c_void);
        impl Drop for Guard {
            fn drop(&mut self) {
                unsafe { CloseHandle(self.0); }
            }
        }
        let _guard = Guard(h);

        let mut pbi: ProcessBasicInformation = std::mem::zeroed();
        let mut ret_len = 0u32;
        if NtQueryInformationProcess(h, 0, &mut pbi as *mut _ as *mut c_void, std::mem::size_of::<ProcessBasicInformation>() as u32, &mut ret_len) != 0
            || pbi.peb_base_address.is_null()
        {
            return None;
        }

        // PEB64: ProcessParameters pointer is at offset 0x20.
        let mut proc_params: *mut c_void = std::ptr::null_mut();
        let mut bytes_read = 0usize;
        if ReadProcessMemory(h, (pbi.peb_base_address as *const u8).add(0x20) as *const c_void, &mut proc_params as *mut _ as *mut c_void, std::mem::size_of::<*mut c_void>(), &mut bytes_read) == 0
            || proc_params.is_null()
        {
            return None;
        }

        // RTL_USER_PROCESS_PARAMETERS64: CurrentDirectory.DosPath (UNICODE_STRING) is at offset 0x38.
        let mut cur_dir: UnicodeString = std::mem::zeroed();
        if ReadProcessMemory(h, (proc_params as *const u8).add(0x38) as *const c_void, &mut cur_dir as *mut _ as *mut c_void, std::mem::size_of::<UnicodeString>(), &mut bytes_read) == 0
            || cur_dir.length == 0
            || cur_dir.buffer.is_null()
        {
            return None;
        }

        let char_count = (cur_dir.length / 2) as usize;
        let mut buf = vec![0u16; char_count];
        if ReadProcessMemory(h, cur_dir.buffer as *const c_void, buf.as_mut_ptr() as *mut c_void, cur_dir.length as usize, &mut bytes_read) == 0 {
            return None;
        }
        let s = String::from_utf16_lossy(&buf).trim_end_matches(['\\', '/']).to_string();
        if s.is_empty() { None } else { Some(s) }
    }
}

#[cfg(all(not(unix), not(windows)))]
fn process_cwd(_pid: u32) -> Option<String> { None }

pub fn kill(id: u64) {
    if let Some(mut s) = sessions().lock().unwrap().remove(&id) {
        let _ = s.child.kill();
    }
}

pub unsafe fn cstr<'a>(p: *const c_char) -> Option<&'a str> {
    if p.is_null() { None } else { CStr::from_ptr(p).to_str().ok() }
}

#[no_mangle]
pub unsafe extern "C" fn te_pty_spawn(
    cwd: *const c_char, cols: u16, rows: u16, on_data: DataCb, on_exit: ExitCb, user: *mut c_void,
) -> u64 {
    cstr(cwd).and_then(|c| spawn(c, cols, rows, on_data, on_exit, user)).unwrap_or(0)
}

#[no_mangle]
pub unsafe extern "C" fn te_pty_write(id: u64, data: *const u8, len: usize) {
    if !data.is_null() {
        write(id, std::slice::from_raw_parts(data, len));
    }
}

#[no_mangle]
pub extern "C" fn te_pty_resize(id: u64, cols: u16, rows: u16) { resize(id, cols, rows) }

/// Shell's current directory (free with `te_string_free`), or NULL.
#[no_mangle]
pub extern "C" fn te_pty_cwd(id: u64) -> *mut c_char {
    match cwd(id) { Some(c) => to_c(c), None => std::ptr::null_mut() }
}

#[no_mangle]
pub extern "C" fn te_pty_kill(id: u64) { kill(id) }

#[no_mangle]
pub extern "C" fn te_pty_has_foreground_process(id: u64) -> i32 {
    if has_foreground_process(id) { 1 } else { 0 }
}

#[cfg(test)]
mod tests {
    use super::*;

    #[test]
    fn a_new_terminal_does_not_inherit_the_launchers_switches() {
        let mut cmd = CommandBuilder::new("sh");
        for name in ["NO_COLOR", "FORCE_COLOR", "CLAUDECODE", "PAGER", "HOME"] {
            cmd.env(name, "x");
        }
        drop_launcher_env(&mut cmd, false);
        assert!(cmd.get_env("NO_COLOR").is_none() && cmd.get_env("FORCE_COLOR").is_none());
        assert!(cmd.get_env("PAGER").is_some()); // your own, unless an agent set it
        drop_launcher_env(&mut cmd, true);
        assert!(cmd.get_env("CLAUDECODE").is_none() && cmd.get_env("PAGER").is_none());
        assert!(cmd.get_env("HOME").is_some());
    }

    #[test]
    fn pty_runs_a_command_and_reports_exit() {
        use std::sync::mpsc::{channel, Sender};
        extern "C" fn on_data(u: *mut c_void, _id: u64, d: *const u8, n: usize) {
            let tx = unsafe { &*(u as *const Sender<Option<Vec<u8>>>) };
            let _ = tx.send(Some(unsafe { std::slice::from_raw_parts(d, n) }.to_vec()));
        }
        extern "C" fn on_exit(u: *mut c_void, _id: u64) {
            let tx = unsafe { &*(u as *const Sender<Option<Vec<u8>>>) };
            let _ = tx.send(None);
        }
        let (tx, rx) = channel::<Option<Vec<u8>>>();
        let tx = Box::new(tx);
        let id = spawn("/tmp", 80, 24, on_data, on_exit, &*tx as *const _ as *mut _).expect("spawn");
        write(id, b"echo pl-marker-$((20+22)); exit\n");
        let mut out = String::new();
        while let Ok(m) = rx.recv_timeout(std::time::Duration::from_secs(10)) {
            match m { Some(b) => out.push_str(&String::from_utf8_lossy(&b)), None => break }
        }
        assert!(out.contains("pl-marker-42"), "output was: {out}");
    }

    #[test]
    fn reports_shell_cwd() {
        extern "C" fn nop_data(_: *mut c_void, _: u64, _: *const u8, _: usize) {}
        extern "C" fn nop_exit(_: *mut c_void, _: u64) {}
        let id = spawn("/tmp", 80, 24, nop_data, nop_exit, std::ptr::null_mut()).expect("spawn");
        let mut got = None;
        for _ in 0..100 { // login shell may need a moment to chdir/exec
            got = cwd(id);
            if got.as_deref().map(|c| c.ends_with("/tmp")).unwrap_or(false) { break; }
            std::thread::sleep(std::time::Duration::from_millis(50));
        }
        kill(id);
        assert!(got.unwrap().ends_with("/tmp"));
    }

    #[cfg(unix)]
    #[test]
    fn reads_argv_of_a_process() {
        let mut child = std::process::Command::new("sleep").arg("30").spawn().unwrap();
        let mut argv = None;
        for _ in 0..80 {
            argv = process_argv(child.id());
            if argv.as_ref().is_some_and(|a| a.len() == 2) { break; }
            std::thread::sleep(std::time::Duration::from_millis(25));
        }
        let _ = child.kill();
        let _ = child.wait();
        assert_eq!(argv.unwrap(), ["sleep", "30"]);
    }

    #[cfg(unix)]
    #[test]
    fn detects_and_cancels_foreground_process() {
        extern "C" fn nop_data(_: *mut c_void, _: u64, _: *const u8, _: usize) {}
        extern "C" fn nop_exit(_: *mut c_void, _: u64) {}
        let id = spawn("/tmp", 80, 24, nop_data, nop_exit, std::ptr::null_mut()).expect("spawn");
        // Wait briefly for the shell to settle at its prompt.
        for _ in 0..40 {
            if cwd(id).is_some() && !has_foreground_process(id) { break; }
            std::thread::sleep(std::time::Duration::from_millis(25));
        }
        assert!(!has_foreground_process(id), "idle shell should not have a foreground process");

        write(id, b"sleep 30\n");
        let mut running = false;
        for _ in 0..80 {
            if has_foreground_process(id) { running = true; break; }
            std::thread::sleep(std::time::Duration::from_millis(25));
        }
        assert!(running, "sleep 30 should be detected as a foreground process");

        write(id, b"\x03");
        let mut stopped = false;
        for _ in 0..80 {
            if !has_foreground_process(id) { stopped = true; break; }
            std::thread::sleep(std::time::Duration::from_millis(25));
        }
        kill(id);
        assert!(stopped, "Ctrl+C should cancel the foreground process");
    }

    // A real zsh with a home of its own: completion is added when the files set none, and left alone otherwise.
    #[cfg(unix)]
    #[test]
    fn zsh_gets_completion_only_when_it_has_none() {
        if !std::path::Path::new("/bin/zsh").exists() {
            return;
        }
        let home = std::env::temp_dir().join(format!("pl-zsh-{}", std::process::id()));
        let shim = home.join("shim");
        std::fs::create_dir_all(&shim).unwrap();
        std::fs::write(shim.join(".zshenv"), ZSHENV).unwrap();
        let run = |rc: &str| {
            std::fs::write(home.join(".zshrc"), rc).unwrap();
            let out = std::process::Command::new("/bin/zsh")
                .args(["-i", "-c", "for f in $precmd_functions; do $f; done; print -r -- \"$+functions[compdef] [$ZDOTDIR] $(zstyle -L ':completion:*' menu)\""])
                .env_clear().env("HOME", &home).env("ZDOTDIR", &shim).output().unwrap();
            String::from_utf8_lossy(&out.stdout).trim().to_string()
        };
        std::fs::create_dir_all(home.join(".cache/coderterm")).unwrap();
        assert_eq!(run(""), "1 [] zstyle ':completion:*' menu select");
        assert_eq!(run("compdef() { : }"), "1 []");
        std::fs::remove_dir_all(&home).ok();
    }

    // What a new tab runs on Windows: it must still reach its prompt.
    #[cfg(windows)]
    #[test]
    fn powershell_starts_with_completion() {
        use std::sync::mpsc::{channel, Sender};
        extern "C" fn on_data(u: *mut c_void, _id: u64, d: *const u8, n: usize) {
            let tx = unsafe { &*(u as *const Sender<Vec<u8>>) };
            let _ = tx.send(unsafe { std::slice::from_raw_parts(d, n) }.to_vec());
        }
        extern "C" fn on_exit(_u: *mut c_void, _id: u64) {}
        set_shell("powershell.exe");
        std::env::set_var("PL_TERM_COMPLETION", "1");
        let (tx, rx) = channel::<Vec<u8>>();
        let tx = Box::into_raw(Box::new(tx));
        let id = spawn(".", 120, 30, on_data, on_exit, tx as *mut c_void).unwrap();
        let mut seen = String::new();
        let end = std::time::Instant::now() + std::time::Duration::from_secs(60);
        while !seen.contains("PS ") && std::time::Instant::now() < end {
            if let Ok(bytes) = rx.recv_timeout(std::time::Duration::from_millis(500)) {
                let text = String::from_utf8_lossy(&bytes).into_owned();
                if text.contains("\x1b[6n") {
                    write(id, b"\x1b[1;1R");
                }
                seen.push_str(&text);
            }
        }
        kill(id);
        assert!(seen.contains("PS "), "no prompt: {seen:?}");
        assert!(!seen.contains("Exception"), "{seen}");
    }
}
