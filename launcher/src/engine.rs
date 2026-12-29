//! Checks the PC and the chosen folder, builds the program for this processor and starts it.
use std::collections::VecDeque;
use std::fs;
use std::io::{Read, Seek, SeekFrom};
use std::os::windows::process::CommandExt;
use std::path::{Path, PathBuf};
use std::process::{Child, Command, Stdio};
use std::sync::atomic::{AtomicBool, AtomicUsize, Ordering::Relaxed};
use std::sync::Mutex;

const NO_WINDOW: u32 = 0x0800_0000;
const BELOW_NORMAL: u32 = 0x0000_4000;
/// What a build needs besides the linked files.
const BUILD_SPACE: u64 = 3 << 30;

#[derive(Clone, Default)]
pub struct Machine {
    pub cpu: String,
    pub threads: usize,
    pub amd: bool,
    pub features: String,
    pub march: String,
    pub usable: bool,
    pub ram_mb: u64,
    pub gpu: String,
    pub vram_mb: u64,
    pub nvidia: bool,
    pub vulkan: bool,
    pub compiler: String,
}

impl Machine {
    /// Video memory the program may fill before it makes room: the rest is for Windows and other programs.
    pub fn budget_mb(&self) -> u64 {
        self.vram_mb * 79 / 100 / 100 * 100
    }
}

pub fn toolkit() -> PathBuf {
    let here = std::env::current_exe().ok().and_then(|exe| exe.parent().map(Path::to_path_buf)).unwrap_or_default();
    here.join("toolkit")
}

fn cpu_name() -> String {
    use std::arch::x86_64::__cpuid;
    let mut bytes = Vec::new();
    if __cpuid(0x8000_0000).eax >= 0x8000_0004 {
        for leaf in 0x8000_0002u32..=0x8000_0004 {
            let part = __cpuid(leaf);
            for value in [part.eax, part.ebx, part.ecx, part.edx] { bytes.extend_from_slice(&value.to_le_bytes()); }
        }
    }
    let name: String = bytes.iter().take_while(|b| **b != 0).map(|b| *b as char).collect();
    name.split_whitespace().collect::<Vec<_>>().join(" ")
}

fn vendor_is_amd() -> bool {
    let id = std::arch::x86_64::__cpuid(0);
    (id.ebx, id.edx, id.ecx) == (u32::from_le_bytes(*b"Auth"), u32::from_le_bytes(*b"enti"), u32::from_le_bytes(*b"cAMD"))
}

pub fn inspect() -> Machine {
    let mut machine = Machine { cpu: cpu_name(), threads: std::thread::available_parallelism().map_or(4, |n| n.get()), amd: vendor_is_amd(), ..Default::default() };
    machine.usable = is_x86_feature_detected!("avx2") && is_x86_feature_detected!("fma") && is_x86_feature_detected!("bmi1") && is_x86_feature_detected!("bmi2")
        && is_x86_feature_detected!("lzcnt") && is_x86_feature_detected!("movbe") && is_x86_feature_detected!("f16c");
    let mut features = vec![];
    if is_x86_feature_detected!("avx512f") && is_x86_feature_detected!("avx512vl") { features.push("AVX-512"); }
    if is_x86_feature_detected!("avx2") { features.push("AVX2"); }
    if is_x86_feature_detected!("fma") { features.push("FMA"); }
    if is_x86_feature_detected!("bmi2") { features.push("BMI2"); }
    machine.features = features.join(", ");
    // The compiler knows the processor best: ask it what "native" means here.
    let clang = toolkit().join("llvm/bin/clang.exe");
    if let Ok(out) = quiet(&clang).args(["--target=x86_64-w64-windows-gnu", "-march=native", "-###", "-c", "-x", "c", "nul", "-o", "nul"]).output() {
        let text = String::from_utf8_lossy(&out.stderr).into_owned();
        machine.march = text.split("\"-target-cpu\" \"").nth(1).and_then(|rest| rest.split('"').next()).unwrap_or("").into();
    }
    if let Ok(out) = quiet(&clang).arg("--version").output() {
        let text = String::from_utf8_lossy(&out.stdout).into_owned();
        machine.compiler = text.lines().next().unwrap_or("").split(" (").next().unwrap_or("").replace("clang version", "LLVM/Clang").trim().into();
    }
    if machine.march.is_empty() { machine.march = "x86-64-v3".into(); }
    crate::win::graphics(&mut machine);
    machine
}

fn quiet(program: &Path) -> Command {
    let mut command = Command::new(program);
    command.creation_flags(NO_WINDOW).stdin(Stdio::null());
    command
}

/// A tool of the toolkit, run inside it with nothing of the PC's own compilers in reach.
fn tool(kit: &Path, program: &str) -> Command {
    let mut command = Command::new(kit.join(program));
    let system = std::env::var("SystemRoot").unwrap_or("C:\\Windows".into());
    command.current_dir(kit).creation_flags(NO_WINDOW | BELOW_NORMAL).stdin(Stdio::null()).stdout(Stdio::piped()).stderr(Stdio::piped());
    command.env_clear().env("SystemRoot", &system).env("PATH", format!("{};{};{system}\\System32", kit.join("gcc/bin").display(), kit.join("llvm/bin").display()))
        .env("TMP", "work").env("TEMP", "work");
    command
}

fn finish(mut command: Command, what: &str) -> Result<String, String> {
    let out = command.output().map_err(|e| format!("{what} could not start: {e}"))?;
    let text = format!("{}{}", String::from_utf8_lossy(&out.stdout), String::from_utf8_lossy(&out.stderr));
    if out.status.success() { return Ok(text); }
    let tail: Vec<&str> = text.split(['\n', '\r']).map(str::trim).filter(|l| !l.is_empty()).collect();
    Err(format!("{what} failed: {}", tail[tail.len().saturating_sub(4)..].join(" | ")))
}

/// Finds the folder with the program in the chosen one, or up to two folders below it.
pub fn find_program(chosen: &Path) -> Result<PathBuf, String> {
    let mut level = vec![chosen.to_path_buf()];
    for _ in 0..3 {
        for folder in &level {
            let program = folder.join("eboot.bin");
            if !program.is_file() { continue; }
            let mut magic = [0u8; 4];
            fs::File::open(&program).and_then(|mut f| f.read_exact(&mut magic)).map_err(|e| format!("The program file cannot be read: {e}"))?;
            if ![[0x7f, 0x45, 0x4c, 0x46], [0x4f, 0x15, 0x3d, 0x1d], [0x54, 0x14, 0xf5, 0xee]].contains(&magic) {
                return Err("This folder's program file is encrypted or damaged. Only a decrypted folder can be built.".into());
            }
            return Ok(folder.clone());
        }
        level = level.iter().filter_map(|f| fs::read_dir(f).ok()).flat_map(|d| d.flatten()).filter(|e| e.file_type().is_ok_and(|t| t.is_dir())).map(|e| e.path()).take(400).collect();
    }
    Err("No program was found here. Choose the folder that holds eboot.bin.".into())
}

#[derive(Clone, Copy, PartialEq)]
pub enum State { Waiting, Running, Done, Failed }

pub const STEPS: [&str; 4] = ["Link your files", "Convert the program", "Compile for this processor", "Put it together"];

/// What a running build shows. The window reads it while the build's threads write it.
pub struct Progress {
    pub done: [AtomicUsize; 4],
    pub total: [AtomicUsize; 4],
    pub state: Mutex<[State; 4]>,
    pub note: Mutex<String>,
    pub cancel: AtomicBool,
    pub result: Mutex<Option<Result<(), String>>>,
}

impl Default for Progress {
    fn default() -> Self {
        Progress { done: Default::default(), total: Default::default(), state: Mutex::new([State::Waiting; 4]), note: Mutex::default(), cancel: AtomicBool::new(false), result: Mutex::default() }
    }
}

impl Progress {
    fn set(&self, step: usize, state: State) { self.state.lock().unwrap()[step] = state; }
    fn stopped(&self) -> Result<(), String> { if self.cancel.load(Relaxed) { Err("The build was stopped.".into()) } else { Ok(()) } }
    fn step<T>(&self, step: usize, work: impl FnOnce() -> Result<T, String>) -> Result<T, String> {
        self.set(step, State::Running);
        let result = work();
        self.set(step, if result.is_ok() { State::Done } else { State::Failed });
        if result.is_err() { self.cancel.store(true, Relaxed); }
        result
    }
}

pub struct Order {
    pub folder: PathBuf,
    pub output: PathBuf,
    pub march: String,
    pub threads: usize,
    pub amd: bool,
}

/// Runs a build to its end and leaves the outcome in the progress.
pub fn build(order: &Order, progress: &Progress) {
    let mut place_is_fine = false;
    let result = build_all(order, progress, &mut place_is_fine);
    if let Err(error) = &result {
        let mut states = progress.state.lock().unwrap();
        for state in states.iter_mut() { if *state == State::Running { *state = State::Failed; } }
        // Never into the user's own files.
        if place_is_fine { let _ = fs::write(order.output.join("build-error.txt"), error); }
    }
    *progress.result.lock().unwrap() = Some(result);
}

fn build_all(order: &Order, progress: &Progress, place_is_fine: &mut bool) -> Result<(), String> {
    let kit = toolkit();
    if !kit.join("compile/files.txt").is_file() { return Err("The toolkit folder next to the launcher is missing. Unpack the launcher again with all its files.".into()); }
    let source = find_program(&order.folder)?;
    let (from, to) = (absolute(&source)?, absolute(&order.output)?);
    if to.starts_with(&from) { return Err("The build cannot go inside the chosen folder. Choose another place for it.".into()); }
    if from.starts_with(&to) { return Err("The build folder holds your own files. Choose another place for it.".into()); }
    fs::create_dir_all(&order.output).map_err(|e| format!("The build folder cannot be made: {e}"))?;
    *place_is_fine = true;
    fs::create_dir_all(kit.join("work")).map_err(|e| format!("The launcher's own folder is write protected, move it somewhere else: {e}"))?;
    if order.output.join("app.exe").is_file() && fs::OpenOptions::new().write(true).open(order.output.join("app.exe")).is_err() {
        return Err("The program is still running. Close it first.".into());
    }
    let _ = fs::remove_file(order.output.join("build-error.txt"));
    let _ = fs::remove_file(order.output.join("build.txt"));
    // Some drives cannot give a file a second name; try it once before counting on it.
    let probe = order.output.join(".link-test");
    let _ = fs::remove_file(&probe);
    let linked = crate::win::same_volume(&source, &order.output) && fs::hard_link(source.join("eboot.bin"), &probe).is_ok();
    let _ = fs::remove_file(&probe);
    let app = order.output.join("app0");
    let (mut files, mut whole) = list_files(&source)?;
    whole.retain(|folder| share_folder(&from.join(folder), &app.join(folder)));
    files.retain(|(file, _)| !whole.iter().any(|folder| file.starts_with(folder)));
    let copied: u64 = if linked { 0 } else { files.iter().map(|f| f.1).sum() };
    let free = crate::win::free_space(&order.output);
    if free < copied + BUILD_SPACE {
        return Err(format!("The drive of the build folder has {} GB free, and the build needs {} GB.", free >> 30, ((copied + BUILD_SPACE) >> 30) + 1));
    }
    let compiled = std::thread::scope(|scope| {
        let front = scope.spawn(|| {
            progress.step(0, || bring_files(&source, &app, &files, linked, progress))?;
            progress.step(1, || convert(&kit, order, &app, progress))
        });
        let compiled = progress.step(2, || compile(&kit, order, progress));
        let front = front.join().unwrap_or_else(|_| Err("The conversion stopped unexpectedly.".into()));
        front.and(compiled)
    })?;
    progress.step(3, || assemble(&kit, order, compiled, progress))
}

/// The true place of a path, also when its last folders do not exist yet.
fn absolute(path: &Path) -> Result<PathBuf, String> {
    let path = std::path::absolute(path).map_err(|e| e.to_string())?;
    for start in path.ancestors() {
        if let Ok(real) = fs::canonicalize(start) { return Ok(real.join(path.strip_prefix(start).unwrap_or(Path::new("")))); }
    }
    Ok(path)
}

/// Lets a folder of the build point to the chosen folder, so its files exist only once. False when it has to be filled instead:
/// the drive knows no such links, or an earlier build made a real folder there.
fn share_folder(from: &Path, to: &Path) -> bool {
    if let Ok(about) = fs::symlink_metadata(to) {
        if about.file_type().is_dir() { return false; }
        if fs::canonicalize(to).is_ok_and(|place| place == from) { return true; }
        // It points somewhere else, or to files that were moved. This removes only the link.
        if fs::remove_dir(to).is_err() { return false; }
    }
    to.parent().is_some_and(|parent| fs::create_dir_all(parent).is_ok()) && crate::win::link_folder(from, to).is_ok()
}

/// The files the program needs, without what other tools leave in such folders, and the top folders that are needed as they are.
fn list_files(root: &Path) -> Result<(Vec<(PathBuf, u64)>, Vec<PathBuf>), String> {
    let (mut files, mut folders, mut whole) = (vec![], vec![PathBuf::new()], vec![]);
    let mut mixed = std::collections::BTreeSet::new();
    let top = |folder: &Path| folder.iter().next().map(PathBuf::from);
    while let Some(folder) = folders.pop() {
        let entries = fs::read_dir(root.join(&folder)).map_err(|e| format!("{} cannot be read: {e}", folder.display()))?;
        for entry in entries {
            let entry = entry.map_err(|e| e.to_string())?;
            let name = entry.file_name().to_string_lossy().to_lowercase();
            let kind = entry.file_type().map_err(|e| e.to_string())?;
            if kind.is_dir() {
                if name == "fakelib" { mixed.extend(top(&folder)); continue; }
                // The converter writes into the module folder, so that one is always the build's own.
                if folder.as_os_str().is_empty() && name != "sce_module" { whole.push(entry.file_name().into()); }
                folders.push(folder.join(entry.file_name()));
            } else if !name.ends_with(".py") && !name.ends_with("bak") && !name.ends_with(".guest.prx") && name != "ampr_emu.index" {
                files.push((folder.join(entry.file_name()), entry.metadata().map_or(0, |m| m.len())));
            } else {
                mixed.extend(top(&folder));
            }
        }
    }
    whole.retain(|folder| !mixed.contains(folder));
    Ok((files, whole))
}

fn parallel<T: Send>(items: Vec<T>, threads: usize, progress: &Progress, work: impl Fn(T) -> Result<(), String> + Sync) -> Result<(), String> {
    let queue = Mutex::new(VecDeque::from(items));
    let failure: Mutex<Option<String>> = Mutex::new(None);
    std::thread::scope(|scope| {
        for _ in 0..threads.max(1) {
            scope.spawn(|| loop {
                let Some(item) = queue.lock().unwrap().pop_front() else { return };
                if failure.lock().unwrap().is_some() { return }
                if let Err(error) = progress.stopped().and_then(|_| work(item)) {
                    failure.lock().unwrap().get_or_insert(error);
                    return;
                }
            });
        }
    });
    failure.into_inner().unwrap().map_or(Ok(()), Err)
}

/// Puts the files in the build folder: as second names of the same data on one drive, as copies otherwise.
fn bring_files(source: &Path, app: &Path, files: &[(PathBuf, u64)], linked: bool, progress: &Progress) -> Result<(), String> {
    progress.total[0].store(files.len(), Relaxed);
    let folders: std::collections::BTreeSet<&Path> = files.iter().filter_map(|f| f.0.parent()).collect();
    for folder in folders { fs::create_dir_all(app.join(folder)).map_err(|e| format!("A folder cannot be made: {e}"))?; }
    parallel(files.iter().collect(), 8, progress, |(file, size)| {
        let (from, to) = (source.join(file), app.join(file));
        if fs::metadata(&to).map_or(true, |m| m.len() != *size) {
            let _ = fs::remove_file(&to);
            if !linked || fs::hard_link(&from, &to).is_err() { fs::copy(&from, &to).map_err(|e| format!("{} cannot be copied: {e}", file.display()))?; }
        }
        progress.done[0].fetch_add(1, Relaxed);
        Ok(())
    })
}

/// The name a module has in the program itself, which some copies keep in capitals only.
fn module_name(program: &[u8], name: &str) -> String {
    let wanted = name.to_lowercase().into_bytes();
    let first = wanted[0];
    program.windows(wanted.len()).find(|w| w[0].to_ascii_lowercase() == first && w.eq_ignore_ascii_case(&wanted)).map_or_else(|| name.into(), |w| String::from_utf8_lossy(w).into_owned())
}

fn convert(kit: &Path, order: &Order, app: &Path, progress: &Progress) -> Result<(), String> {
    progress.total[1].store(100, Relaxed);
    let program = fs::read(app.join("eboot.bin")).map_err(|e| format!("The program cannot be read: {e}"))?;
    let modules = app.join("sce_module");
    fs::create_dir_all(&modules).map_err(|e| e.to_string())?;
    // Every module folder of the program counts; the first one that has a module wins.
    let mut have: Vec<String> = fs::read_dir(&modules).map_err(|e| e.to_string())?.flatten().map(|e| e.file_name().to_string_lossy().to_lowercase()).collect();
    for outer in fs::read_dir(app).map_err(|e| e.to_string())?.flatten().filter(|e| e.path().is_dir()) {
        let Some(folder) = fs::read_dir(outer.path()).ok().and_then(|d| d.flatten().find(|e| e.path().is_dir() && e.file_name().eq_ignore_ascii_case("sce_module"))) else { continue };
        for module in fs::read_dir(folder.path()).map_err(|e| e.to_string())?.flatten() {
            let name = module.file_name().to_string_lossy().into_owned();
            if !name.to_lowercase().ends_with(".prx") || have.contains(&name.to_lowercase()) { continue; }
            have.push(name.to_lowercase());
            fs::copy(module.path(), modules.join(module_name(&program, &name))).map_err(|e| format!("A module cannot be copied: {e}"))?;
        }
    }
    drop(program);
    // The converter writes next to the program, so it works in the build folder.
    let mut command = tool(kit, "tools/relinker.exe");
    command.current_dir(&order.output).arg("--windows");
    if !order.amd { command.arg("--to-intel"); }
    let log = kit.join("work/convert.txt");
    let file = fs::File::create(&log).map_err(|e| e.to_string())?;
    let errors = file.try_clone().map_err(|e| e.to_string())?;
    let mut child = command.args(["app0/eboot.bin", "app.exe"]).stdout(file).stderr(errors).spawn().map_err(|e| format!("The converter could not start: {e}"))?;
    let started = std::time::Instant::now();
    let status = loop {
        if progress.cancel.load(Relaxed) { let _ = child.kill(); }
        if let Some(status) = child.try_wait().map_err(|e| e.to_string())? { break status; }
        // It reports each part on its own; its usual length says more about the whole.
        progress.done[1].store((started.elapsed().as_secs_f32() / 40.0 * 100.0).min(95.0) as usize, Relaxed);
        std::thread::sleep(std::time::Duration::from_millis(150));
    };
    progress.stopped()?;
    if !status.success() {
        let text = String::from_utf8_lossy(&fs::read(&log).unwrap_or_default()).into_owned();
        let last: Vec<&str> = text.split(['\n', '\r']).map(str::trim).filter(|l| !l.is_empty()).collect();
        return Err(format!("The program could not be converted: {}", last[last.len().saturating_sub(3)..].join(" | ")));
    }
    progress.done[1].store(100, Relaxed);
    Ok(())
}

fn stamp(path: &Path) -> String {
    fs::metadata(path).map_or(String::new(), |m| format!("{} {:?}", m.len(), m.modified().ok()))
}

/// Compiles the graphics part for this processor. Returns None when that failed and the ready-made one serves instead.
fn compile(kit: &Path, order: &Order, progress: &Progress) -> Result<Option<PathBuf>, String> {
    match compile_own(kit, order, progress) {
        Ok(path) => Ok(Some(path)),
        Err(error) => {
            progress.stopped()?;
            if !kit.join("ready/libSceAgcDriver.prx").is_file() { return Err(error); }
            let _ = fs::write(order.output.join("build-note.txt"), &error);
            *progress.note.lock().unwrap() = "Compiling did not work here, so the ready-made version for all processors is used. Details are in build-note.txt.".into();
            Ok(None)
        }
    }
}

fn compile_own(kit: &Path, order: &Order, progress: &Progress) -> Result<PathBuf, String> {
    let read = |name: &str| fs::read_to_string(kit.join(name)).map_err(|e| format!("{name} is missing from the toolkit: {e}"));
    let fill = |text: &str| text.replace("{T}", ".").replace("{W}", "work").replace("{MARCH}", &format!("-march={}", order.march));
    let work = kit.join("work");
    let list = read("compile/files.txt")?;
    struct Job { program: String, group: String, source: String, object: String }
    let (mut jobs, mut groups, mut archives): (Vec<Job>, Vec<(String, String)>, Vec<(String, Vec<String>)>) = (vec![], vec![], vec![]);
    for line in list.lines() {
        let mut parts = line.split('\t');
        let (Some(library), Some(group), Some(source)) = (parts.next(), parts.next().and_then(|g| g.parse::<usize>().ok()), parts.next()) else { return Err("The toolkit's file list is damaged.".into()) };
        while groups.len() <= group {
            let text = fill(&read(&format!("compile/group{}.txt", groups.len()))?);
            let (program, arguments) = text.split_once('\n').ok_or("The toolkit is damaged.")?;
            fs::write(work.join(format!("group{}.rsp", groups.len())), arguments).map_err(|e| e.to_string())?;
            groups.push((format!("llvm/bin/{program}.exe"), text.clone()));
        }
        let object = format!("work/obj/{library}/{}.obj", jobs.len());
        if archives.last().map_or(true, |a: &(String, Vec<String>)| a.0 != library) {
            archives.push((library.into(), vec![]));
            fs::create_dir_all(work.join("obj").join(library)).map_err(|e| e.to_string())?;
        }
        archives.last_mut().unwrap().1.push(object.clone());
        jobs.push(Job { program: groups[group].0.clone(), group: format!("@work/group{group}.rsp"), source: source.into(), object });
    }
    // What was compiled before stays, unless the processor, the options or the source changed.
    let same = groups.iter().map(|g| g.1.as_str()).collect::<String>() + &stamp(&kit.join("llvm/bin/clang.exe")) + &stamp(&kit.join("compile/files.txt"));
    let known = fs::read_to_string(work.join("options.txt")).is_ok_and(|text| text == same);
    if !known {
        let _ = fs::remove_file(work.join("options.txt"));
        for job in &jobs { let _ = fs::remove_file(kit.join(&job.object)); }
        fs::write(work.join("options.txt"), &same).map_err(|e| e.to_string())?;
    }
    progress.total[2].store(jobs.len() + 6, Relaxed);
    // The largest files first, so none is left to wait for at the end.
    jobs.sort_by_key(|job| std::cmp::Reverse(fs::metadata(kit.join(&job.source)).map_or(0, |m| m.len())));
    parallel(jobs, order.threads, progress, |job| {
        let object = kit.join(&job.object);
        if !object.is_file() {
            let part = format!("{}.part", job.object);
            let mut command = tool(kit, &job.program);
            command.args([job.group.as_str(), "-o", &part, "-c", &format!("./{}", job.source)]);
            let mut result = finish(command, &format!("Compiling {}", job.source.rsplit('/').next().unwrap_or("")));
            if result.is_err() {
                // Short of memory, or a virus scanner held a file: once more, alone.
                progress.stopped()?;
                static ALONE: Mutex<()> = Mutex::new(());
                let _alone = ALONE.lock().unwrap();
                let mut command = tool(kit, &job.program);
                command.args([job.group.as_str(), "-o", &part, "-c", &format!("./{}", job.source)]);
                result = finish(command, &format!("Compiling {}", job.source.rsplit('/').next().unwrap_or("")));
            }
            result?;
            fs::rename(kit.join(&part), &object).map_err(|e| e.to_string())?;
        }
        progress.done[2].fetch_add(1, Relaxed);
        Ok(())
    })?;
    for (library, objects) in &archives {
        let archive = work.join(format!("lib{library}.a"));
        let _ = fs::remove_file(&archive);
        fs::write(work.join("archive.rsp"), objects.join("\n")).map_err(|e| e.to_string())?;
        let mut command = tool(kit, "llvm/bin/llvm-ar.exe");
        command.args(["qcs", &format!("work/lib{library}.a"), "@work/archive.rsp"]);
        finish(command, "Collecting")?;
    }
    progress.done[2].fetch_add(2, Relaxed);
    progress.stopped()?;
    fs::write(work.join("link.rsp"), fill(&read("link/link.txt")?)).map_err(|e| e.to_string())?;
    let result = work.join("libSceAgcDriver.prx");
    let _ = fs::remove_file(&result);
    // The linker itself: the compiler driver fails in folders with letters outside the PC's code page.
    let mut command = tool(kit, "gcc/bin/ld.exe");
    command.arg("@work/link.rsp");
    finish(command, "Linking")?;
    progress.done[2].fetch_add(2, Relaxed);
    let mut command = tool(kit, "gcc/bin/objcopy.exe");
    command.args(["--rename-section", ".eh_frame=.ehfram", "--rename-section", ".eh_fram=.ehfram", "work/libSceAgcDriver.prx"]);
    finish(command, "Finishing")?;
    let mut command = tool(kit, "tools/nid_patcher.exe");
    command.args(["libSceAgcDriver", "--preserve-export-list", "tools/libc.exports", "work/libSceAgcDriver.prx"]);
    finish(command, "Finishing")?;
    progress.done[2].fetch_add(2, Relaxed);
    Ok(result)
}

/// Compiles the graphics part and puts it where it is wanted, without a program to build it for.
pub fn compile_only(order: &Order, target: &Path) -> Result<(), String> {
    let kit = toolkit();
    fs::create_dir_all(kit.join("work")).map_err(|e| e.to_string())?;
    let made = compile_own(&kit, order, &Progress::default())?;
    fs::create_dir_all(target.parent().unwrap_or(Path::new("."))).map_err(|e| e.to_string())?;
    fs::copy(made, target).map(|_| ()).map_err(|e| e.to_string())
}

fn assemble(kit: &Path, order: &Order, own: Option<PathBuf>, progress: &Progress) -> Result<(), String> {
    let folder = order.output.join("libs");
    fs::create_dir_all(&folder).map_err(|e| e.to_string())?;
    let files: Vec<PathBuf> = fs::read_dir(kit.join("libs")).map_err(|e| e.to_string())?.flatten().map(|e| e.path()).collect();
    if files.len() < 100 { return Err("The toolkit's libraries are missing. Unpack the launcher again.".into()); }
    progress.total[3].store(files.len() + 1, Relaxed);
    parallel(files, 8, progress, |file| {
        let name = file.file_name().unwrap_or_default();
        if !name.eq_ignore_ascii_case("libSceAgcDriver.prx") { fs::copy(&file, folder.join(name)).map_err(|e| format!("A library cannot be copied: {e}"))?; }
        progress.done[3].fetch_add(1, Relaxed);
        Ok(())
    })?;
    let tuned = own.is_some();
    fs::copy(own.unwrap_or_else(|| kit.join("ready/libSceAgcDriver.prx")), folder.join("libSceAgcDriver.prx")).map_err(|e| format!("The compiled library cannot be copied: {e}"))?;
    if tuned { let _ = fs::remove_file(order.output.join("build-note.txt")); }
    fs::write(order.output.join("build.txt"), format!("version={}\nprocessor={}\n", crate::update::VERSION, if tuned { order.march.as_str() } else { "x86-64-v3" })).map_err(|e| e.to_string())?;
    progress.done[3].fetch_add(1, Relaxed);
    Ok(())
}

/// The launcher version a finished build was made with. Builds before 0.3.0 do not tell.
pub fn built_with(output: &Path) -> Option<String> {
    fs::read_to_string(output.join("build.txt")).ok()?.lines().find_map(|l| l.strip_prefix("version=").map(Into::into))
}

/// The processor a finished build is for.
pub fn built_for(output: &Path) -> Option<String> {
    if !output.join("app.exe").is_file() || !output.join("libs/libSceAgcDriver.prx").is_file() { return None; }
    fs::read_to_string(output.join("build.txt")).ok()?.lines().find_map(|l| l.strip_prefix("processor=").map(Into::into))
}

#[derive(Clone)]
pub struct Options {
    pub block_internet: bool,
    pub skip_intro: bool,
    pub full_resolution: bool,
    pub vibration: bool,
    pub monitor: u32,
}

impl Default for Options {
    fn default() -> Self { Options { block_internet: true, skip_intro: false, full_resolution: false, vibration: true, monitor: 0 } }
}

/// The settings file the program's own menu uses too, so both always show the same choices.
fn settings(output: &Path) -> PathBuf { output.join("settings.txt") }

pub fn read_options(output: &Path, options: &mut Options) {
    for line in fs::read_to_string(settings(output)).unwrap_or_default().lines() {
        match line.split_once('=') {
            Some(("block_internet", v)) => options.block_internet = v != "0",
            Some(("skip_intro", v)) => options.skip_intro = v == "1",
            Some(("full_resolution", v)) => options.full_resolution = v == "1",
            _ => {}
        }
    }
}

pub fn write_options(output: &Path, options: &Options) -> Result<(), String> {
    let text = fs::read_to_string(settings(output)).unwrap_or_default();
    let own = [("block_internet", options.block_internet), ("skip_intro", options.skip_intro), ("full_resolution", options.full_resolution)];
    let mut lines: Vec<String> = text.lines().filter(|l| !own.iter().any(|o| l.split('=').next() == Some(o.0))).map(Into::into).collect();
    lines.extend(own.iter().map(|o| format!("{}={}", o.0, o.1 as u8)));
    fs::write(settings(output), lines.join("\n") + "\n").map_err(|e| format!("The settings cannot be saved: {e}"))
}

pub fn launch(output: &Path, options: &Options, machine: &Machine) -> Result<Child, String> {
    for entry in fs::read_dir(output.join("app0")).map_err(|e| format!("The build is not complete: {e}"))?.flatten() {
        if fs::metadata(entry.path()).is_err() { return Err("Your files are no longer where they were. Choose their folder again and press Build.".into()); }
    }
    write_options(output, options)?;
    fs::create_dir_all(output.join("logs")).map_err(|e| e.to_string())?;
    let _ = fs::rename(output.join("logs/play.log"), output.join("logs/play-before.log"));
    let log = fs::File::create(output.join("logs/play.log")).map_err(|e| e.to_string())?;
    let errors = log.try_clone().map_err(|e| e.to_string())?;
    let flag = |on: bool| if on { "1" } else { "0" };
    let mut command = Command::new(output.join("app.exe"));
    command.current_dir(output).stdin(Stdio::null()).stdout(log).stderr(errors).creation_flags(NO_WINDOW)
        .env("ANYPS5_SETTINGS_FILE", settings(output))
        .env("ANYPS5_BLOCK_INTERNET", flag(options.block_internet))
        .env("ANYPS5_SKIP_INTRO", flag(options.skip_intro))
        .env("ANYPS5_REDUCED_POWER_MODE", flag(!options.full_resolution))
        .env("ANYPS5_DISPLAY_INDEX", options.monitor.to_string())
        .env("APS5_OUTPUT_RESOLUTION", "1920x1080")
        .env("KYTY_LATE_EVICTION", "1");
    if !options.vibration { command.env("ANYPS5_RUMBLE", "0"); }
    if machine.vram_mb >= 4096 { command.env("KYTY_MEMORY_BUDGET_MB", machine.budget_mb().to_string()); }
    command.spawn().map_err(|e| format!("The program could not start: {e}"))
}

/// Copies saves and compiled shaders of an earlier build. What the new build has is kept beside it.
pub fn bring_over(earlier: &Path, output: &Path) -> Result<(), String> {
    if !earlier.join("_sd").is_dir() { return Err("No saves were found there. Choose a folder with an earlier build.".into()); }
    if absolute(earlier)? == absolute(output)? { return Err("That is this build's own folder.".into()); }
    for name in ["_sd", "_PipelineCache"] {
        let (from, to) = (earlier.join(name), output.join(name));
        if !from.is_dir() { continue; }
        let fresh = output.join(format!("{name}.new"));
        let _ = fs::remove_dir_all(&fresh);
        copy_tree(&from, &fresh)?;
        if to.is_dir() {
            let number = (1..).find(|n| !output.join(format!("{name}.before{n}")).exists()).unwrap_or(1);
            fs::rename(&to, output.join(format!("{name}.before{number}"))).map_err(|e| format!("The present saves cannot be set aside: {e}"))?;
        }
        fs::rename(&fresh, &to).map_err(|e| e.to_string())?;
    }
    Ok(())
}

fn copy_tree(from: &Path, to: &Path) -> Result<(), String> {
    fs::create_dir_all(to).map_err(|e| e.to_string())?;
    for entry in fs::read_dir(from).map_err(|e| e.to_string())?.flatten() {
        let target = to.join(entry.file_name());
        if entry.path().is_dir() { copy_tree(&entry.path(), &target)?; } else { fs::copy(entry.path(), target).map_err(|e| format!("A file cannot be copied: {e}"))?; }
    }
    Ok(())
}

/// The end of the last run's log, for a program that closed at once.
pub fn last_words(output: &Path) -> String {
    let Ok(mut file) = fs::File::open(output.join("logs/play.log")) else { return String::new() };
    let length = file.metadata().map_or(0, |m| m.len());
    let _ = file.seek(SeekFrom::Start(length.saturating_sub(4000)));
    let mut bytes = vec![];
    let _ = file.read_to_end(&mut bytes);
    let text = String::from_utf8_lossy(&bytes).into_owned();
    text.lines().rev().find(|l| !l.trim().is_empty()).unwrap_or("").trim().chars().take(160).collect()
}
