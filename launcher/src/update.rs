//! Looks for a newer release, downloads it, checks it and puts it in this one's place.
use crate::unzip;
use std::fs;
use std::io::Write;
use std::path::{Path, PathBuf};
use std::sync::atomic::{AtomicBool, AtomicUsize, Ordering::Relaxed};
use std::sync::{Arc, Mutex};
use windows::core::{w, HSTRING, PCWSTR};
use windows::Data::Json::{JsonObject, JsonValueType};
use windows::Win32::Networking::WinHttp::*;
use windows::Win32::Security::Cryptography::{BCryptHash, BCRYPT_SHA256_ALG_HANDLE};

pub const VERSION: &str = env!("CARGO_PKG_VERSION");
/// Where releases are asked for, and where a download may come from. Only a test build has other addresses.
const LATEST: &str = match option_env!("RECOMP_TEST_LATEST") { Some(url) => url, None => "https://api.github.com/repos/NicholasBly/ShowNative/releases/latest" };
const DOWNLOADS: &str = match option_env!("RECOMP_TEST_DOWNLOADS") { Some(url) => url, None => "https://github.com/NicholasBly/ShowNative/releases/download/" };
/// What an update replaces. Builds, saves and settings are not among it.
const PARTS: [&str; 4] = ["toolkit", "licences", "README.txt", PROGRAM];
const PROGRAM: &str = "recomp-launcher.exe";
const STOPPED: &str = "The update was stopped.";

#[derive(Clone, Debug, PartialEq)]
pub struct Release { pub version: String, pub notes: String, url: String, size: usize, sha256: String }

impl Release { pub fn sample(version: &str, notes: &str) -> Self { Release { version: version.into(), notes: notes.into(), url: String::new(), size: 0, sha256: String::new() } } }

#[derive(Clone, PartialEq)]
pub enum News { Quiet, Checking, Newest, Found(Release), Problem(String), Loading, Unpacking, Installing, Installed }

#[derive(Default)]
pub struct Update { news: Mutex<Option<News>>, pub done: AtomicUsize, pub total: AtomicUsize, pub cancel: AtomicBool }

impl Update {
    pub fn news(&self) -> News { self.news.lock().unwrap().clone().unwrap_or(News::Quiet) }
    pub fn set(&self, news: News) { *self.news.lock().unwrap() = Some(news); }
    pub fn busy(&self) -> bool { matches!(self.news(), News::Loading | News::Unpacking | News::Installing | News::Installed) }
    fn stopped(&self) -> Result<(), String> { if self.cancel.load(Relaxed) { Err(STOPPED.into()) } else { Ok(()) } }
}

/// The numbers of a version such as 0.3.0 or v0.3.0; anything else is no version.
fn numbers(version: &str) -> Option<[u32; 3]> {
    let mut parts = version.trim().trim_start_matches(['v', 'V']).split('.');
    let mut all = [0; 3];
    for (i, place) in all.iter_mut().enumerate() { *place = match parts.next() { Some(part) => part.parse().ok()?, None if i > 0 => 0, None => return None }; }
    if parts.next().is_some() { None } else { Some(all) }
}

pub fn newer(there: &str, here: &str) -> bool { matches!((numbers(there), numbers(here)), (Some(a), Some(b)) if a > b) }

/// Asks for the newest release on its own thread. `asked` says that the user pressed the button, so every outcome is shown.
pub fn check(update: &Arc<Update>, asked: bool) {
    if update.busy() || update.news() == News::Checking { return; }
    update.set(News::Checking);
    let update = update.clone();
    std::thread::spawn(move || {
        let outcome = latest();
        update.set(match outcome {
            Ok(release) if newer(&release.version, VERSION) => News::Found(release),
            Ok(_) => News::Newest,
            Err(error) if asked => News::Problem(error),
            Err(_) => News::Quiet,
        });
    });
}

/// The outcome of a check in one line, for the command line.
pub fn report() -> String {
    match latest() { Ok(r) => format!("{VERSION} here, {} released, {}", r.version, if newer(&r.version, VERSION) { "an update" } else { "nothing newer" }), Err(error) => error }
}

fn latest() -> Result<Release, String> {
    let mut text = vec![];
    get(LATEST, |part, _| { text.extend_from_slice(part); if text.len() > 4 << 20 { Err("The answer is too long.".into()) } else { Ok(()) } })?;
    read_release(&String::from_utf8_lossy(&text)).ok_or("The newest release could not be read.".into())
}

fn read_release(text: &str) -> Option<Release> {
    let all = JsonObject::Parse(&HSTRING::from(text)).ok()?;
    let word = |o: &JsonObject, name: &str| { let v = o.GetNamedValue(&HSTRING::from(name)).ok()?; if v.ValueType().ok()? == JsonValueType::String { Some(v.GetString().ok()?.to_string()) } else { None } };
    let version = word(&all, "tag_name")?;
    numbers(&version)?;
    let version = version.trim_start_matches(['v', 'V']).to_string();
    let notes = word(&all, "body").unwrap_or_default();
    let assets = all.GetNamedArray(&HSTRING::from("assets")).ok()?;
    let files: Vec<JsonObject> = (0..assets.Size().ok()?).filter_map(|i| assets.GetObjectAt(i).ok()).collect();
    let file = files.iter().find(|f| word(f, "name").is_some_and(|n| { let n = n.to_lowercase(); n.ends_with(".zip") && n.contains("launcher") }));
    // A release without the package is no update; its version still tells that one is out.
    let (url, size, sha256) = file.map(|f| (word(f, "browser_download_url").unwrap_or_default(), f.GetNamedNumber(&HSTRING::from("size")).unwrap_or(0.0) as usize, word(f, "digest").unwrap_or_default().trim_start_matches("sha256:").to_lowercase())).unwrap_or_default();
    Some(Release { version, notes, url, size, sha256 })
}

struct Handle(*mut std::ffi::c_void);
impl Handle { fn new(handle: *mut std::ffi::c_void) -> Result<Self, String> { if handle.is_null() { Err("No connection to the release page.".into()) } else { Ok(Handle(handle)) } } }
impl Drop for Handle { fn drop(&mut self) { unsafe { let _ = WinHttpCloseHandle(self.0); } } }

/// Reads an address piece by piece; `sink` gets each piece and the whole length, when the server tells it.
fn get(url: &str, mut sink: impl FnMut(&[u8], usize) -> Result<(), String>) -> Result<(), String> {
    let (secure, rest) = if let Some(rest) = url.strip_prefix("https://") { (true, rest) } else if let Some(rest) = url.strip_prefix("http://").filter(|_| option_env!("RECOMP_TEST_LATEST").is_some()) { (false, rest) } else { return Err("The address of the update is not allowed.".into()) };
    let (host, path) = rest.split_at(rest.find('/').unwrap_or(rest.len()));
    let (host, port) = host.split_once(':').map_or((host, if secure { 443 } else { 80 }), |(h, p)| (h, p.parse().unwrap_or(0)));
    let offline = |_| "No connection to the release page. Check your internet connection.".to_string();
    unsafe {
        let agent = HSTRING::from(format!("RecompLauncher/{VERSION}"));
        let session = Handle::new(WinHttpOpen(&agent, WINHTTP_ACCESS_TYPE_AUTOMATIC_PROXY, PCWSTR::null(), PCWSTR::null(), 0))?;
        let _ = WinHttpSetTimeouts(session.0, 10_000, 10_000, 15_000, 30_000);
        let server = Handle::new(WinHttpConnect(session.0, &HSTRING::from(host), port, 0))?;
        let request = Handle::new(WinHttpOpenRequest(server.0, w!("GET"), &HSTRING::from(path), PCWSTR::null(), PCWSTR::null(), std::ptr::null(), if secure { WINHTTP_FLAG_SECURE } else { WINHTTP_OPEN_REQUEST_FLAGS(0) }))?;
        WinHttpSendRequest(request.0, None, None, 0, 0, 0).map_err(offline)?;
        WinHttpReceiveResponse(request.0, std::ptr::null_mut()).map_err(offline)?;
        let ask = |what: u32| { let (mut value, mut size) = (0u32, 4u32); WinHttpQueryHeaders(request.0, what | WINHTTP_QUERY_FLAG_NUMBER, PCWSTR::null(), Some((&mut value as *mut u32).cast()), &mut size, std::ptr::null_mut()).ok().map(|_| value) };
        match ask(WINHTTP_QUERY_STATUS_CODE).unwrap_or(0) {
            200 => {}
            403 | 429 => return Err("The release page was asked too often. Try again in an hour.".into()),
            code => return Err(format!("The release page answered with error {code}. Try again later.")),
        }
        let total = ask(WINHTTP_QUERY_CONTENT_LENGTH).unwrap_or(0) as usize;
        let mut part = vec![0u8; 256 << 10];
        loop {
            let mut count = 0;
            WinHttpReadData(request.0, part.as_mut_ptr().cast(), part.len() as u32, &mut count).map_err(|_| "The connection broke off. Try again.")?;
            if count == 0 { return Ok(()); }
            sink(&part[..count as usize], total)?;
        }
    }
}

fn sha256(data: &[u8]) -> Result<String, String> {
    let mut sum = [0u8; 32];
    unsafe { BCryptHash(BCRYPT_SHA256_ALG_HANDLE, None, data, &mut sum) }.ok().map_err(|_| "The download cannot be checked.")?;
    Ok(sum.iter().map(|b| format!("{b:02x}")).collect())
}

/// Downloads and installs a release on its own thread. Nothing is replaced before all of it is there and checked.
pub fn install(update: &Arc<Update>, release: &Release, home: &Path) {
    update.cancel.store(false, Relaxed);
    update.done.store(0, Relaxed);
    update.total.store(release.size, Relaxed);
    update.set(News::Loading);
    let (update, release, home) = (update.clone(), release.clone(), home.to_path_buf());
    std::thread::spawn(move || {
        let result = fetch(&update, &release, &home).and_then(|_| { update.stopped()?; update.set(News::Installing); swap(&home) });
        update.set(match result {
            Ok(()) => News::Installed,
            Err(error) => { let _ = fs::remove_dir_all(home.join("update")); if error == STOPPED { News::Quiet } else { News::Problem(error) } }
        });
    });
}

fn fetch(update: &Update, release: &Release, home: &Path) -> Result<(), String> {
    if release.url.is_empty() { return Err("This release has no package yet. Try again later.".into()); }
    if !release.url.starts_with(DOWNLOADS) || release.sha256.len() != 64 { return Err("This release cannot be checked, so it is not installed. Download it from the release page.".into()); }
    let place = home.join("update");
    let _ = fs::remove_dir_all(&place);
    fs::create_dir_all(place.join("new")).map_err(|e| format!("The launcher's folder is write protected: {e}"))?;
    if crate::win::free_space(home) < 1 << 30 { return Err("The update needs 1 GB of free space on the launcher's drive.".into()); }
    let mut data = Vec::with_capacity(release.size.min(1 << 30));
    get(&release.url, |part, _| {
        update.stopped()?;
        data.extend_from_slice(part);
        update.done.store(data.len(), Relaxed);
        if data.len() > release.size { Err("The download is larger than announced.".into()) } else { Ok(()) }
    })?;
    if data.len() != release.size || sha256(&data)? != release.sha256 { return Err("The download is damaged. Try again.".into()); }
    update.done.store(0, Relaxed);
    update.set(News::Unpacking);
    unpack(update, &data, &place.join("new"))
}

fn unpack(update: &Update, data: &[u8], to: &Path) -> Result<(), String> {
    let all = unzip::entries(data)?;
    // The package may sit in a folder of its own inside the archive.
    let front = all.iter().filter_map(|e| e.name.strip_suffix(PROGRAM)).filter(|f| f.is_empty() || f.ends_with('/')).min_by_key(|f| f.len()).ok_or("The archive holds no launcher.")?.to_string();
    let files: Vec<(&unzip::Entry, PathBuf)> = all.iter().filter_map(|e| Some((e, e.name.strip_prefix(&front)?))).filter(|(_, n)| PARTS.contains(&n.split('/').next().unwrap_or(""))).map(|(e, n)| Ok((e, to.join(unzip::safe(n)?)))).collect::<Result<_, String>>()?;
    update.total.store(files.len(), Relaxed);
    for folder in files.iter().filter_map(|f| f.1.parent()).collect::<std::collections::BTreeSet<_>>() { fs::create_dir_all(folder).map_err(|e| e.to_string())?; }
    let next = AtomicUsize::new(0);
    std::thread::scope(|scope| {
        let workers: Vec<_> = (0..std::thread::available_parallelism().map_or(2, |n| n.get()).min(8)).map(|_| scope.spawn(|| {
            while let Some((entry, target)) = files.get(next.fetch_add(1, Relaxed)) {
                update.stopped()?;
                fs::File::create(target).and_then(|mut f| f.write_all(&unzip::unpack(data, entry).map_err(std::io::Error::other)?)).map_err(|e| format!("A file of the update cannot be written: {e}"))?;
                update.done.fetch_add(1, Relaxed);
            }
            Ok(())
        })).collect();
        workers.into_iter().map(|w| w.join().unwrap_or_else(|_| Err("Unpacking stopped unexpectedly.".into()))).collect::<Result<Vec<()>, String>>()
    })?;
    for part in ["toolkit/compile/files.txt", "toolkit/ready/libSceAgcDriver.prx", PROGRAM] { if !to.join(part).is_file() { return Err(format!("The update is not complete: {part} is missing.")); } }
    Ok(())
}

/// Sets the present files aside and moves the new ones in. A running program can be renamed, so this works on the launcher itself too.
fn swap(home: &Path) -> Result<(), String> {
    let (new, old) = (home.join("update/new"), home.join("update/old"));
    fs::create_dir_all(&old).map_err(|e| e.to_string())?;
    let mut moved: Vec<(PathBuf, PathBuf)> = vec![];
    for part in PARTS {
        let (fresh, here, aside) = (new.join(part), home.join(part), old.join(part));
        if !fresh.exists() { continue; }
        let mut steps = vec![];
        if here.exists() { steps.push((here.clone(), aside)); }
        steps.push((fresh, here));
        for (from, to) in steps {
            if let Err(error) = patient(&from, &to) {
                for (from, to) in moved.iter().rev() { let _ = patient(to, from); }
                return Err(format!("{part} is in use, so nothing was changed. Close what uses this folder and try again ({}).", error.raw_os_error().unwrap_or(0)));
            }
            moved.push((from, to));
        }
    }
    Ok(())
}

/// Renames, and gives a virus scanner that holds the file a moment to let go.
fn patient(from: &Path, to: &Path) -> std::io::Result<()> {
    let mut result = fs::rename(from, to);
    for _ in 0..20 { if result.is_ok() { break; } std::thread::sleep(std::time::Duration::from_millis(150)); result = fs::rename(from, to); }
    result
}

/// Starts the launcher that was just installed.
pub fn restart(home: &Path) -> bool { std::process::Command::new(home.join(PROGRAM)).arg("--updated").current_dir(home).spawn().is_ok() }

/// Clears away what an update left, once the earlier launcher has closed.
pub fn tidy(home: PathBuf) {
    if !home.join("update").is_dir() { return; }
    std::thread::spawn(move || {
        // An update that was cut off between two moves left a part only among the old ones.
        for part in PARTS { let old = home.join("update/old").join(part); if old.exists() && !home.join(part).exists() { let _ = fs::rename(old, home.join(part)); } }
        for _ in 0..40 { if fs::remove_dir_all(home.join("update")).is_ok() { break; } std::thread::sleep(std::time::Duration::from_millis(500)); }
    });
}

#[cfg(test)]
mod tests {
    use super::*;
    #[test]
    fn versions_compare_by_number() {
        for (there, here, is) in [("0.4.0", "0.3.0", true), ("v0.4.0", "0.3.0", true), ("0.10.0", "0.9.9", true), ("1.0", "0.9.9", true), ("0.3.0", "0.3.0", false), ("0.2.9", "0.3.0", false), ("nightly", "0.3.0", false), ("0.4.0-rc1", "0.3.0", false), ("", "0.3.0", false), ("1.2.3.4", "0.3.0", false)] {
            assert_eq!(newer(there, here), is, "{there} after {here}");
        }
    }
    #[test]
    fn releases_are_read() {
        let r = read_release(r#"{"tag_name":"0.4.0","body":null,"assets":[{"name":"notes.txt","size":1,"browser_download_url":"x"},{"name":"Recomp.Launcher.zip","size":12,"digest":"sha256:AB","browser_download_url":"https://a/b.zip"}]}"#).unwrap();
        assert_eq!((r.version.as_str(), r.notes.as_str(), r.url.as_str(), r.size, r.sha256.as_str()), ("0.4.0", "", "https://a/b.zip", 12, "ab"));
        assert!(read_release(r#"{"tag_name":"0.4.0","assets":[]}"#).unwrap().url.is_empty());
        for bad in ["", "{}", "[]", r#"{"tag_name":"next","assets":[]}"#, r#"{"tag_name":5}"#] { assert!(read_release(bad).is_none(), "{bad}"); }
    }
    #[test]
    fn a_failed_swap_changes_nothing() {
        let home = std::env::temp_dir().join(format!("recomp-swap-{}", std::process::id()));
        let _ = fs::remove_dir_all(&home);
        let lay = |base: &Path, word: &str| { for part in PARTS { let p = base.join(part); if part.contains('.') { fs::create_dir_all(base).unwrap(); fs::write(p, word).unwrap(); } else { fs::create_dir_all(&p).unwrap(); fs::write(p.join("a"), word).unwrap(); } } };
        let read = |part: &str| fs::read_to_string(if part.contains('.') { home.join(part) } else { home.join(part).join("a") }).unwrap();
        lay(&home, "old"); lay(&home.join("update/new"), "new");
        // The last part cannot be moved while something holds it without sharing.
        use std::os::windows::fs::OpenOptionsExt;
        let held = fs::OpenOptions::new().read(true).share_mode(0).open(home.join(PROGRAM)).unwrap();
        assert!(swap(&home).is_err());
        drop(held);
        for part in PARTS { assert_eq!(read(part), "old", "{part}"); }
        let _ = fs::remove_dir_all(home.join("update"));
        lay(&home.join("update/new"), "new");
        swap(&home).unwrap();
        for part in PARTS { assert_eq!(read(part), "new", "{part}"); }
        fs::remove_dir_all(&home).unwrap();
    }
}
