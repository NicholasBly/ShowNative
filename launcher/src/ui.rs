//! The launcher's window: draws the pages and answers mouse and keyboard.
use crate::ball::Ball;
use crate::engine::{self, Machine, Options, Order, Progress, State, STEPS};
use crate::update::{self, News, Update, VERSION};
use crate::win;
use std::cell::RefCell;
use std::path::{Path, PathBuf};
use std::sync::atomic::Ordering::Relaxed;
use std::sync::{Arc, Mutex};
use std::time::Instant;
use windows::core::{w, Interface, Result, BOOL, HSTRING, PCWSTR};
use windows::Win32::Foundation::*;
use windows::Win32::Graphics::Direct2D::Common::*;
use windows::Win32::Graphics::Direct2D::*;
use windows::Win32::Graphics::DirectWrite::*;
use windows::Win32::Graphics::Dwm::{DwmSetWindowAttribute, DWMWA_CAPTION_COLOR, DWMWA_TEXT_COLOR, DWMWA_USE_IMMERSIVE_DARK_MODE};
use windows::Win32::Graphics::Dxgi::Common::DXGI_FORMAT_B8G8R8A8_UNORM;
use windows::Win32::Graphics::Gdi::*;
use windows::Win32::System::Com::*;
use windows::Win32::System::LibraryLoader::GetModuleHandleW;
use windows::Win32::UI::HiDpi::{AdjustWindowRectExForDpi, GetDpiForSystem, GetDpiForWindow};
use windows::Win32::UI::Input::KeyboardAndMouse::*;
use windows::Win32::UI::Shell::*;
use windows::Win32::UI::WindowsAndMessaging::*;
use windows_numerics::Vector2;

pub const WIDTH: f32 = 1060.0;
pub const HEIGHT: f32 = 680.0;
const LEFT: f32 = 432.0;
const RIGHT: f32 = 1020.0;
const BALL: f32 = 300.0;

const FIELD: u32 = 0x10291e;
const LANE: u32 = 0x143125;
const CARD: u32 = 0x1a3a2d;
const LINE: u32 = 0x2f5443;
const CHALK: u32 = 0xf4f0e4;
const DIM: u32 = 0xa9bdb1;
const SEAM: u32 = 0xc62f3a;
const SEAM_HOT: u32 = 0xdb4450;
const CLAY: u32 = 0xdb9a5b;

#[derive(Clone, Copy, PartialEq, Debug)]
pub enum Act { Folder, Output, Build, Cancel, Play, Setup, Open, Saves, Internet, Intro, Resolution, Vibration, Monitor, Check, Update, Later, Stop }

#[derive(Clone, Copy, PartialEq)]
pub enum Page { Setup, Building, Ready }

pub struct App {
    pub page: Page,
    pub machine: Arc<Mutex<Option<Machine>>>,
    pub folder: Option<PathBuf>,
    pub problem: String,
    pub output: PathBuf,
    pub options: Options,
    pub monitors: Vec<String>,
    pub progress: Arc<Progress>,
    pub started: Instant,
    pub message: String,
    pub running: Option<(std::process::Child, Instant)>,
    regions: Vec<(D2D_RECT_F, Act, bool)>,
    focus: Option<Act>,
    keys: bool,
    hover: Option<Act>,
    pressed: Option<Act>,
    ball: Ball,
    pixels: Vec<u8>,
    birth: Instant,
    last_ball: f32,
    pub update: Arc<Update>,
    /// The version the user said "not now" to, for this run.
    later: String,
    updated: bool,
}

pub fn home() -> PathBuf { std::env::current_exe().ok().and_then(|e| e.parent().map(Path::to_path_buf)).unwrap_or_default() }

impl App {
    pub fn new() -> Self {
        let mut app = App { page: Page::Setup, machine: Default::default(), folder: None, problem: String::new(), output: home().join("build"), options: Options::default(), monitors: win::monitors(),
            progress: Default::default(), started: Instant::now(), message: String::new(), running: None, regions: vec![], focus: None, keys: false, hover: None, pressed: None, ball: Ball::new(), pixels: vec![], birth: Instant::now(), last_ball: -1.0, update: Default::default(), later: String::new(), updated: false };
        for line in std::fs::read_to_string(home().join("launcher.txt")).unwrap_or_default().lines() {
            match line.split_once('=') {
                Some(("folder", v)) if !v.is_empty() => app.folder = Some(v.into()),
                Some(("output", v)) if !v.is_empty() => app.output = v.into(),
                Some(("monitor", v)) => app.options.monitor = v.parse().unwrap_or(0),
                Some(("vibration", v)) => app.options.vibration = v != "0",
                _ => {}
            }
        }
        if app.options.monitor as usize >= app.monitors.len() { app.options.monitor = 0; }
        engine::read_options(&app.output, &mut app.options);
        if engine::built_for(&app.output).is_some() { app.page = Page::Ready; }
        app
    }

    /// Whether the finished build is from an earlier launcher.
    fn stale(&self) -> bool { engine::built_for(&self.output).is_some() && engine::built_with(&self.output).as_deref() != Some(VERSION) }

    /// After an update: the build is still the earlier one, so its page comes first.
    pub fn after_update(&mut self) { self.updated = true; self.page = Page::Setup; }

    /// Shows an update without asking for one, for a picture of the window.
    pub fn offer(&mut self, version: &str, notes: &str) {
        self.update.set(if version.is_empty() { News::Loading } else { News::Found(update::Release::sample(version, notes)) });
        self.update.done.store(43_000_000, Relaxed); self.update.total.store(129_000_000, Relaxed);
    }

    /// The release the window should offer now.
    fn offered(&self) -> Option<update::Release> {
        match self.update.news() { News::Found(release) if release.version != self.later && self.page != Page::Building && self.running.is_none() => Some(release), _ => None }
    }

    fn remember(&self) {
        let text = format!("folder={}\noutput={}\nmonitor={}\nvibration={}\n", self.folder.as_deref().unwrap_or(Path::new("")).display(), self.output.display(), self.options.monitor, self.options.vibration as u8);
        let _ = std::fs::write(home().join("launcher.txt"), text);
    }

    fn machine(&self) -> Option<Machine> { self.machine.lock().unwrap().clone() }

    fn choose(&mut self, folder: PathBuf) {
        match engine::find_program(&folder) {
            Ok(found) => {
                self.problem.clear();
                // On the same drive the files need no second copy, so the build goes there by default.
                if !win::same_volume(&found, &self.output) && engine::built_for(&self.output).is_none() {
                    let near = found.ancestors().skip(1).find(|p| !p.join("eboot.bin").exists()).unwrap_or(&found).join("Recomp Build");
                    if near.parent().is_some_and(|p| p.is_dir()) { self.output = near; }
                }
                self.folder = Some(found);
            }
            Err(error) => { self.problem = error; self.folder = None; }
        }
        self.remember();
    }

    fn overall(&self) -> f32 {
        let part = |i: usize| { let total = self.progress.total[i].load(Relaxed); if total == 0 { 0.0 } else { (self.progress.done[i].load(Relaxed) as f32 / total as f32).min(1.0) } };
        part(0) * 0.05 + part(1) * 0.1 + part(2) * 0.8 + part(3) * 0.05
    }

    /// What changes by itself: the build's end and the end of a run.
    fn watch(&mut self, window: HWND) {
        if self.page == Page::Building {
            let result = self.progress.result.lock().unwrap().take();
            match result {
                Some(Ok(())) => { self.page = Page::Ready; self.message = self.progress.note.lock().unwrap().clone(); if self.message.is_empty() { self.message = "Built. Everything is ready.".into(); } self.focus = Some(Act::Play); }
                Some(Err(error)) => { self.page = Page::Setup; self.problem = error; }
                None => {}
            }
        }
        if self.offered().is_some() && !matches!(self.focus, Some(Act::Update | Act::Later)) { self.focus = Some(Act::Update); self.keys = true; }
        if self.update.news() == News::Installed {
            if update::restart(&home()) { unsafe { let _ = DestroyWindow(window); } return; }
            self.update.set(News::Problem("The update is in place. Close the launcher and start it again.".into()));
        }
        if let Some((child, since)) = &mut self.running {
            if let Ok(Some(status)) = child.try_wait() {
                let short = since.elapsed().as_secs() < 30 && !status.success();
                self.message = if short { format!("It closed right away. Last log line: {}", engine::last_words(&self.output)) } else if status.success() { "Welcome back.".into() } else { "It closed unexpectedly. The log is in the build folder, in logs.".into() };
                self.running = None;
                engine::read_options(&self.output, &mut self.options);
                unsafe { let _ = ShowWindow(window, SW_RESTORE); }
            }
        }
    }

    /// Does what a control stands for. Folder questions are asked before, with the answer in `picked`.
    fn act(&mut self, act: Act, picked: Option<PathBuf>, window: HWND) {
        match act {
            Act::Folder => if let Some(folder) = picked { self.choose(folder) },
            Act::Output => if let Some(folder) = picked {
                let empty = std::fs::read_dir(&folder).map_or(true, |mut d| d.next().is_none());
                self.output = if empty || engine::built_for(&folder).is_some() || folder.join("build-error.txt").is_file() { folder } else { folder.join("Recomp Build") };
                self.problem.clear();
                engine::read_options(&self.output, &mut self.options);
                self.remember();
                if engine::built_for(&self.output).is_some() { self.page = Page::Ready; self.message = "This folder holds a finished build.".into(); }
            },
            Act::Build => if let (Some(folder), Some(machine)) = (self.folder.clone(), self.machine()) {
                self.progress = Default::default();
                self.started = Instant::now();
                self.problem.clear();
                self.page = Page::Building;
                self.focus = None;
                let order = Order { folder, output: self.output.clone(), march: machine.march.clone(), threads: compile_threads(&machine), amd: machine.amd };
                let progress = self.progress.clone();
                std::thread::spawn(move || engine::build(&order, &progress));
            },
            Act::Cancel => self.progress.cancel.store(true, Relaxed),
            Act::Play => match engine::launch(&self.output, &self.options, &self.machine().unwrap_or_default()) {
                Ok(child) => { self.running = Some((child, Instant::now())); self.message = "Starting.".into(); unsafe { let _ = ShowWindow(window, SW_MINIMIZE); } }
                Err(error) => self.message = error,
            },
            Act::Setup => { self.page = Page::Setup; self.message.clear(); self.focus = None; }
            Act::Open => unsafe { ShellExecuteW(None, w!("open"), &HSTRING::from(self.output.as_os_str()), None, None, SW_SHOWNORMAL); },
            Act::Saves => if let Some(folder) = picked {
                self.message = match engine::bring_over(&folder, &self.output) { Ok(()) => "Saves copied. The earlier build still has its own.".into(), Err(error) => error };
            },
            Act::Check => { self.later.clear(); update::check(&self.update, true); }
            Act::Update => if let Some(release) = self.offered() { self.focus = Some(Act::Stop); update::install(&self.update, &release, &home()); },
            Act::Later => { self.later = self.offered().map(|r| r.version).unwrap_or_default(); self.focus = None; }
            Act::Stop => self.update.cancel.store(true, Relaxed),
            Act::Internet => self.options.block_internet ^= true,
            Act::Intro => self.options.skip_intro ^= true,
            Act::Resolution => self.options.full_resolution ^= true,
            Act::Vibration => self.options.vibration ^= true,
            Act::Monitor => self.options.monitor = (self.options.monitor + 1) % self.monitors.len().max(1) as u32,
        }
        if matches!(act, Act::Internet | Act::Intro | Act::Resolution | Act::Vibration | Act::Monitor) {
            if let Err(error) = engine::write_options(&self.output, &self.options) { self.message = error; }
            self.remember();
        }
    }

    fn at(&self, x: f32, y: f32) -> Option<Act> {
        self.regions.iter().find(|(r, _, on)| *on && x >= r.left && x < r.right && y >= r.top && y < r.bottom).map(|r| r.1)
    }

    fn step_focus(&mut self, back: bool) {
        let all: Vec<Act> = self.regions.iter().filter(|r| r.2).map(|r| r.1).collect();
        if all.is_empty() { return; }
        let next = match self.focus.and_then(|f| all.iter().position(|a| *a == f)) {
            Some(i) => (i + if back { all.len() - 1 } else { 1 }) % all.len(),
            None => if back { all.len() - 1 } else { 0 },
        };
        self.focus = Some(all[next]);
        self.keys = true;
    }
}

/// Each compiler needs about 1.2 GB for the largest files, so little memory means fewer at once.
pub fn compile_threads(machine: &Machine) -> usize { machine.threads.min(((machine.ram_mb / 1200) as usize).max(2)) }

pub struct Fonts { factory: IDWriteFactory, d2d: ID2D1Factory }

impl Fonts {
    pub fn new() -> Result<Self> {
        unsafe { Ok(Fonts { factory: DWriteCreateFactory(DWRITE_FACTORY_TYPE_SHARED)?, d2d: D2D1CreateFactory(D2D1_FACTORY_TYPE_SINGLE_THREADED, None)? }) }
    }
}

struct Pen<'a> { to: &'a ID2D1RenderTarget, fonts: &'a Fonts }

#[derive(Clone, Copy)]
struct Style { size: f32, face: PCWSTR, weight: i32, colour: u32, align: DWRITE_TEXT_ALIGNMENT, wrap: bool }
const HEAD: PCWSTR = w!("Bahnschrift");
const BODY: PCWSTR = w!("Segoe UI");
const fn body(size: f32, colour: u32) -> Style { Style { size, face: BODY, weight: 400, colour, align: DWRITE_TEXT_ALIGNMENT_LEADING, wrap: false } }
const fn head(size: f32, colour: u32) -> Style { Style { size, face: HEAD, weight: 600, colour, align: DWRITE_TEXT_ALIGNMENT_LEADING, wrap: false } }

fn rect(left: f32, top: f32, right: f32, bottom: f32) -> D2D_RECT_F { D2D_RECT_F { left, top, right, bottom } }
fn colour(value: u32, a: f32) -> D2D1_COLOR_F { D2D1_COLOR_F { r: (value >> 16 & 255) as f32 / 255.0, g: (value >> 8 & 255) as f32 / 255.0, b: (value & 255) as f32 / 255.0, a } }

impl Pen<'_> {
    fn brush(&self, value: u32, a: f32) -> ID2D1SolidColorBrush { unsafe { self.to.CreateSolidColorBrush(&colour(value, a), None).unwrap() } }
    fn fill(&self, r: D2D_RECT_F, radius: f32, value: u32) { unsafe { self.to.FillRoundedRectangle(&D2D1_ROUNDED_RECT { rect: r, radiusX: radius, radiusY: radius }, &self.brush(value, 1.0)) } }
    fn frame(&self, r: D2D_RECT_F, radius: f32, value: u32, width: f32) { unsafe { self.to.DrawRoundedRectangle(&D2D1_ROUNDED_RECT { rect: r, radiusX: radius, radiusY: radius }, &self.brush(value, 1.0), width, None) } }
    fn line(&self, a: (f32, f32), b: (f32, f32), value: u32, width: f32) { unsafe { self.to.DrawLine(Vector2 { X: a.0, Y: a.1 }, Vector2 { X: b.0, Y: b.1 }, &self.brush(value, 1.0), width, None) } }
    fn layout(&self, text: &str, width: f32, height: f32, style: Style) -> IDWriteTextLayout {
        unsafe {
            let format = self.fonts.factory.CreateTextFormat(style.face, None, DWRITE_FONT_WEIGHT(style.weight), DWRITE_FONT_STYLE_NORMAL, DWRITE_FONT_STRETCH_NORMAL, style.size, w!("en-us")).unwrap();
            let _ = format.SetTextAlignment(style.align);
            let _ = format.SetWordWrapping(if style.wrap { DWRITE_WORD_WRAPPING_WRAP } else { DWRITE_WORD_WRAPPING_NO_WRAP });
            let wide: Vec<u16> = text.encode_utf16().collect();
            let layout = self.fonts.factory.CreateTextLayout(&wide, &format, width, height).unwrap();
            if let Ok(sign) = self.fonts.factory.CreateEllipsisTrimmingSign(&format) {
                let _ = layout.SetTrimming(&DWRITE_TRIMMING { granularity: DWRITE_TRIMMING_GRANULARITY_CHARACTER, ..Default::default() }, &sign);
            }
            layout
        }
    }
    /// Writes text and returns its height.
    fn text(&self, text: &str, r: D2D_RECT_F, style: Style) -> f32 {
        let layout = self.layout(text, r.right - r.left, r.bottom - r.top, style);
        let mut size = DWRITE_TEXT_METRICS::default();
        unsafe {
            let _ = layout.GetMetrics(&mut size);
            self.to.DrawTextLayout(Vector2 { X: r.left, Y: r.top }, &layout, &self.brush(style.colour, 1.0), D2D1_DRAW_TEXT_OPTIONS_CLIP);
        }
        size.height
    }
}

/// Shortens a path in its middle, where it says least.
fn short(path: &Path, limit: usize) -> String {
    let text: Vec<char> = path.display().to_string().chars().collect();
    if text.len() <= limit { return text.into_iter().collect(); }
    let head = limit / 3;
    text[..head].iter().collect::<String>() + "…" + &text[text.len() - (limit - head - 1)..].iter().collect::<String>()
}

/// Release notes as a few short lines, without the signs that format them.
fn plain(notes: &str) -> String {
    let lines: Vec<String> = notes.lines().map(|l| l.trim().trim_start_matches(['#', ' ']).replace("**", "").replace('`', "")).filter(|l| !l.is_empty() && !l.starts_with('<') && !l.starts_with("![")).map(|l| match l.strip_prefix("- ").or(l.strip_prefix("* ")) { Some(rest) => format!("•  {rest}"), None => l }).collect();
    let mut text = lines[..lines.len().min(7)].join("\n");
    if lines.len() > 7 { text += "\n…"; }
    text
}

impl App {
    fn button(&mut self, pen: &Pen, r: D2D_RECT_F, label: &str, act: Act, on: bool, main: bool) {
        let hot = on && (self.hover == Some(act));
        let down = on && self.pressed == Some(act) && hot;
        let r = if down { rect(r.left, r.top + 1.0, r.right, r.bottom + 1.0) } else { r };
        match (main, on) {
            (true, true) => pen.fill(r, 6.0, if hot { SEAM_HOT } else { SEAM }),
            (true, false) => pen.fill(r, 6.0, LINE),
            (false, _) => { if hot { pen.fill(r, 6.0, LINE); } pen.frame(r, 6.0, if on { 0x5d8572 } else { LINE }, 1.2); }
        }
        let size = if main { 18.0 } else { 14.0 };
        let style = Style { align: DWRITE_TEXT_ALIGNMENT_CENTER, weight: 600, ..if main { head(size, if on { CHALK } else { DIM }) } else { body(size, if on { CHALK } else { 0x7d9488 }) } };
        let height = size * 1.33;
        pen.text(label, rect(r.left, (r.top + r.bottom - height) / 2.0, r.right, r.bottom), style);
        self.ring(pen, r, act);
        self.regions.push((r, act, on));
    }

    fn ring(&self, pen: &Pen, r: D2D_RECT_F, act: Act) {
        if self.keys && self.focus == Some(act) { pen.frame(rect(r.left - 3.0, r.top - 3.0, r.right + 3.0, r.bottom + 3.0), 8.0, CLAY, 2.0); }
    }

    fn switch(&mut self, pen: &Pen, y: f32, label: &str, note: &str, act: Act, on: bool) {
        let r = rect(LEFT, y, RIGHT, y + 54.0);
        if self.hover == Some(act) { pen.fill(rect(LEFT - 10.0, y, RIGHT + 10.0, y + 54.0), 6.0, CARD); }
        pen.text(label, rect(LEFT, y + 6.0, RIGHT - 70.0, y + 30.0), Style { weight: 600, ..body(15.0, CHALK) });
        pen.text(note, rect(LEFT, y + 28.0, RIGHT - 70.0, y + 50.0), body(13.0, DIM));
        let track = rect(RIGHT - 46.0, y + 15.0, RIGHT, y + 39.0);
        pen.fill(track, 12.0, if on { SEAM } else { FIELD });
        if !on { pen.frame(track, 12.0, 0x5d8572, 1.4); }
        let x = if on { RIGHT - 12.0 } else { RIGHT - 34.0 };
        pen.fill(rect(x - 8.0, y + 19.0, x + 8.0, y + 35.0), 8.0, if on { CHALK } else { DIM });
        self.ring(pen, rect(LEFT - 7.0, y + 1.0, RIGHT + 7.0, y + 53.0), act);
        self.regions.push((r, act, true));
    }

    fn row(&self, pen: &Pen, y: f32, name: &str, value: &str, note: &str) {
        pen.text(name, rect(LEFT + 18.0, y + 1.0, LEFT + 118.0, y + 24.0), body(13.0, DIM));
        pen.text(value, rect(LEFT + 122.0, y, RIGHT - 16.0, y + 22.0), Style { weight: 600, ..body(14.0, CHALK) });
        if !note.is_empty() { pen.text(note, rect(LEFT + 122.0, y + 19.0, RIGHT - 16.0, y + 40.0), body(12.5, DIM)); }
    }

    pub fn paint(&mut self, to: &ID2D1RenderTarget, fonts: &Fonts, scale: f32, still: Option<f32>) {
        let pen = Pen { to, fonts };
        self.regions.clear();
        unsafe { to.Clear(Some(&colour(FIELD, 1.0))); }
        // Mown lanes of the outfield behind the ball.
        for lane in 0..3 { pen.fill(rect(lane as f32 * 128.0 + 8.0, 0.0, lane as f32 * 128.0 + 72.0, HEIGHT), 0.0, LANE); }
        pen.line((392.0, 0.0), (392.0, HEIGHT), LINE, 1.0);
        self.paint_ball(&pen, scale, still);
        let middle = |s: Style| Style { align: DWRITE_TEXT_ALIGNMENT_CENTER, ..s };
        pen.text("Recomp Launcher", rect(0.0, 474.0, 392.0, 520.0), middle(head(31.0, CHALK)));
        let status = match self.page {
            Page::Setup if self.folder.is_none() => "Choose your files to begin",
            Page::Setup => "Ready to build",
            Page::Building => "Building for this PC",
            Page::Ready if self.running.is_some() => "Running",
            Page::Ready => "Ready to play",
        };
        pen.text(status, rect(0.0, 516.0, 392.0, 545.0), middle(body(15.0, DIM)));
        self.paint_version(&pen);
        match self.page { Page::Setup => self.paint_setup(&pen), Page::Building => self.paint_building(&pen), Page::Ready => self.paint_ready(&pen) }
        self.paint_update(&pen);
    }

    /// The launcher's own version, below the ball, with the way to a newer one.
    fn paint_version(&mut self, pen: &Pen) {
        let middle = |s: Style| Style { align: DWRITE_TEXT_ALIGNMENT_CENTER, wrap: true, ..s };
        let news = self.update.news();
        let (text, tone) = match &news {
            News::Checking => ("Looking for a newer version…".into(), DIM),
            News::Newest => (format!("Version {VERSION} is the newest."), DIM),
            News::Found(release) => (format!("Version {VERSION}. {} is out.", release.version), CLAY),
            News::Problem(error) => (error.clone(), CLAY),
            _ => (format!("Version {VERSION}"), DIM),
        };
        let free = self.page != Page::Building && self.running.is_none() && news != News::Checking;
        self.button(pen, rect(106.0, 558.0, 286.0, 592.0), "Check for updates", Act::Check, free, false);
        pen.text(&text, rect(24.0, 600.0, 368.0, 676.0), middle(body(13.0, tone)));
    }

    /// The question about a newer version, and then its progress. Nothing behind it can be pressed.
    fn paint_update(&mut self, pen: &Pen) {
        let (offer, news) = (self.offered(), self.update.news());
        if offer.is_none() && !self.update.busy() { return; }
        self.regions.clear();
        unsafe { pen.to.FillRectangle(&rect(0.0, 0.0, WIDTH, HEIGHT), &pen.brush(0x03100a, 0.66)); }
        let notes = offer.as_ref().map(|r| plain(&r.notes)).unwrap_or_default();
        let (left, right) = (280.0, 780.0);
        let room = if notes.is_empty() { 0.0 } else { 20.0 + 18.5 * notes.lines().count() as f32 };
        let (top, bottom) = (HEIGHT / 2.0 - 112.0 - room / 2.0, HEIGHT / 2.0 + 112.0 + room / 2.0);
        pen.fill(rect(left, top, right, bottom), 10.0, CARD);
        pen.frame(rect(left, top, right, bottom), 10.0, LINE, 1.2);
        let (from, to) = (left + 28.0, right - 28.0);
        if let Some(release) = offer {
            pen.text(&format!("Version {} is available", release.version), rect(from, top + 22.0, to, top + 56.0), head(23.0, CHALK));
            pen.text(&format!("You have {VERSION}. The update replaces the launcher's files. Your saves, settings and present build stay; press Build afterwards to use the new version."), rect(from, top + 60.0, to, top + 130.0), Style { wrap: true, ..body(14.0, DIM) });
            if !notes.is_empty() { pen.text(&notes, rect(from, top + 134.0, to, bottom - 74.0), body(13.0, CHALK)); }
            self.button(pen, rect(to - 160.0, bottom - 64.0, to, bottom - 22.0), "OK, update", Act::Update, true, true);
            self.button(pen, rect(to - 280.0, bottom - 64.0, to - 172.0, bottom - 22.0), "Not now", Act::Later, true, false);
            return;
        }
        let (done, total) = (self.update.done.load(Relaxed), self.update.total.load(Relaxed));
        let part = if total == 0 { 0.0 } else { (done as f32 / total as f32).min(1.0) };
        let (title, note, part) = match news {
            News::Loading => ("Downloading the update", format!("{} of {} MB", done / 1_000_000, total / 1_000_000), part * 0.8),
            News::Unpacking => ("Unpacking the update", format!("{done} of {total} files"), 0.8 + part * 0.18),
            _ => ("Installing the update", "The launcher starts again by itself.".into(), 1.0),
        };
        pen.text(title, rect(from, top + 30.0, to, top + 64.0), head(23.0, CHALK));
        pen.fill(rect(from, top + 84.0, to, top + 92.0), 4.0, LINE);
        if part > 0.0 { pen.fill(rect(from, top + 84.0, from + (to - from) * part.max(0.02), top + 92.0), 4.0, SEAM); }
        pen.text(&note, rect(from, top + 104.0, to, top + 128.0), body(14.0, DIM));
        let stopping = self.update.cancel.load(Relaxed);
        self.button(pen, rect(to - 130.0, bottom - 64.0, to, bottom - 24.0), if stopping { "Stopping…" } else { "Stop" }, Act::Stop, !stopping && matches!(self.update.news(), News::Loading | News::Unpacking), false);
    }

    fn paint_ball(&mut self, pen: &Pen, scale: f32, still: Option<f32>) {
        let time = still.unwrap_or_else(|| self.birth.elapsed().as_secs_f32());
        // While it builds the ball turns faster.
        let speed = if self.page == Page::Building { 1.5 } else { 0.55 };
        let step = if self.last_ball < 0.0 { time } else { (time - self.last_ball).clamp(0.0, 0.2) };
        self.last_ball = time;
        self.angle_add(step * speed);
        let size = (BALL * scale).round().max(16.0) as usize;
        let mut pixels = std::mem::take(&mut self.pixels);
        self.ball.draw(size, self.angle(), &mut pixels);
        let (x, y) = (196.0 - BALL / 2.0, 128.0);
        // Its shadow on the grass.
        for ring in 0..7 {
            let grow = ring as f32;
            unsafe { pen.to.FillEllipse(&D2D1_ELLIPSE { point: Vector2 { X: 204.0, Y: y + BALL + 10.0 }, radiusX: 66.0 + grow * 9.0, radiusY: 5.0 + grow * 1.6 }, &pen.brush(0x03100a, 0.09)); }
        }
        unsafe {
            let about = D2D1_BITMAP_PROPERTIES { pixelFormat: D2D1_PIXEL_FORMAT { format: DXGI_FORMAT_B8G8R8A8_UNORM, alphaMode: D2D1_ALPHA_MODE_PREMULTIPLIED }, dpiX: 96.0, dpiY: 96.0 };
            if let Ok(bitmap) = pen.to.CreateBitmap(D2D_SIZE_U { width: size as u32, height: size as u32 }, Some(pixels.as_ptr().cast()), size as u32 * 4, &about) {
                pen.to.DrawBitmap(&bitmap, Some(&rect(x, y, x + BALL, y + BALL)), 1.0, D2D1_BITMAP_INTERPOLATION_MODE_LINEAR, None);
            }
        }
        self.pixels = pixels;
    }

    fn angle(&self) -> f32 { ANGLE.with(|a| *a.borrow()) }
    fn angle_add(&self, by: f32) { ANGLE.with(|a| { let mut a = a.borrow_mut(); *a = (*a + by) % std::f32::consts::TAU; }) }

    fn paint_setup(&mut self, pen: &Pen) {
        let machine = self.machine();
        pen.text("Your files", rect(LEFT, 34.0, RIGHT, 64.0), head(19.0, CHALK));
        let path = self.folder.as_deref().map_or("No folder chosen yet".into(), |p| short(p, 58));
        pen.text(&path, rect(LEFT, 63.0, RIGHT - 160.0, 86.0), body(14.0, if self.folder.is_some() { CHALK } else { DIM }));
        pen.text("The decrypted folder with eboot.bin. It is never changed.", rect(LEFT, 84.0, RIGHT - 160.0, 106.0), body(12.5, DIM));
        self.button(pen, rect(RIGHT - 144.0, 54.0, RIGHT, 92.0), "Choose folder", Act::Folder, true, false);
        pen.line((LEFT, 120.0), (RIGHT, 120.0), LINE, 1.0);
        pen.text("Build folder", rect(LEFT, 134.0, RIGHT, 164.0), head(19.0, CHALK));
        pen.text(&short(&self.output, 58), rect(LEFT, 163.0, RIGHT - 160.0, 186.0), body(14.0, CHALK));
        let place = match &self.folder {
            Some(folder) if win::same_volume(folder, &self.output) => "Same drive as your files: they are linked, not copied.".into(),
            _ => format!("{} GB free on this drive. Your files are linked where it can.", win::free_space(&self.output) >> 30),
        };
        pen.text(&place, rect(LEFT, 184.0, RIGHT - 160.0, 206.0), body(12.5, DIM));
        self.button(pen, rect(RIGHT - 144.0, 154.0, RIGHT, 192.0), "Change", Act::Output, true, false);

        pen.fill(rect(LEFT, 224.0, RIGHT, 548.0), 8.0, CARD);
        pen.text("Built for this PC", rect(LEFT + 18.0, 237.0, RIGHT, 264.0), head(19.0, CHALK));
        let mut usable = false;
        match &machine {
            None => { pen.text("Looking at your processor and graphics card…", rect(LEFT + 18.0, 272.0, RIGHT, 300.0), body(14.0, DIM)); }
            Some(m) => {
                usable = m.usable && m.vulkan;
                self.row(pen, 272.0, "Processor", &m.cpu, &format!("{} threads. {}", m.threads, m.features));
                self.row(pen, 318.0, "Graphics", if m.gpu.is_empty() { "None found" } else { &m.gpu }, &format!("{:.0} GB. The program may fill {:.1} GB{}", m.vram_mb as f32 / 1024.0, m.budget_mb() as f32 / 1000.0, if m.nvidia { ", with Reflex available." } else { "." }));
                self.row(pen, 364.0, "Memory", &format!("{:.0} GB", m.ram_mb as f32 / 1024.0), &format!("Compiles {} files at a time.", compile_threads(m)));
                self.row(pen, 410.0, "Compiler", &format!("{} (MinGW-w64), included", m.compiler), "No downloads and nothing to install.");
                self.row(pen, 456.0, "Optimized", &format!("-O3 -march={}", m.march), "Profile-guided: tuned with measurements from real play.");
                self.row(pen, 502.0, "Program", if m.amd { "Converted to native Windows code" } else { "Converted to native code for Intel" }, if m.amd { "Your processor runs it directly, without emulation." } else { "Instructions only AMD has are replaced." });
            }
        }
        let (text, tone) = match &machine {
            _ if !self.problem.is_empty() => (self.problem.clone(), CLAY),
            Some(m) if !m.usable => ("This processor lacks AVX2, which the program needs.".into(), CLAY),
            Some(m) if !m.vulkan => ("Vulkan is missing. Install your graphics card maker's driver first.".into(), CLAY),
            _ if self.updated && self.folder.is_some() => (format!("Updated to version {VERSION}. Press Build to bring your build up to date. Saves and settings stay."), CHALK),
            _ => ("The first build takes a few minutes. Later ones reuse it.".into(), DIM),
        };
        pen.text(&text, rect(LEFT, 566.0, RIGHT - 190.0, 660.0), Style { wrap: true, ..body(13.5, tone) });
        self.button(pen, rect(RIGHT - 170.0, 570.0, RIGHT, 618.0), "Build", Act::Build, usable && self.folder.is_some(), true);
        if engine::built_for(&self.output).is_some() { pen.text("Replaces the build, keeps saves", rect(RIGHT - 250.0, 626.0, RIGHT, 646.0), Style { align: DWRITE_TEXT_ALIGNMENT_TRAILING, ..body(12.0, DIM) }); }
    }

    fn paint_building(&mut self, pen: &Pen) {
        let states = *self.progress.state.lock().unwrap();
        let part = self.overall();
        pen.text(&format!("{:.0}%", part * 100.0), rect(LEFT, 38.0, RIGHT, 120.0), head(64.0, CHALK));
        let spent = self.started.elapsed().as_secs();
        pen.text(&format!("{}:{:02}", spent / 60, spent % 60), rect(LEFT, 78.0, RIGHT, 110.0), Style { align: DWRITE_TEXT_ALIGNMENT_TRAILING, ..head(20.0, DIM) });
        pen.fill(rect(LEFT, 126.0, RIGHT, 134.0), 4.0, LINE);
        if part > 0.0 { pen.fill(rect(LEFT, 126.0, LEFT + (RIGHT - LEFT) * part.max(0.015), 134.0), 4.0, SEAM); }
        for (i, name) in STEPS.iter().enumerate() {
            let y = 172.0 + i as f32 * 78.0;
            let (done, total) = (self.progress.done[i].load(Relaxed), self.progress.total[i].load(Relaxed));
            let state = states[i];
            let tone = match state { State::Waiting => 0x7d9488, _ => CHALK };
            let mark = rect(LEFT, y + 2.0, LEFT + 22.0, y + 24.0);
            match state {
                State::Done => { pen.fill(mark, 11.0, CHALK); pen.line((LEFT + 6.0, y + 13.5), (LEFT + 10.0, y + 17.5), FIELD, 2.2); pen.line((LEFT + 10.0, y + 17.5), (LEFT + 16.5, y + 9.0), FIELD, 2.2); }
                State::Running => { pen.frame(mark, 11.0, CLAY, 2.0); pen.fill(rect(LEFT + 6.0, y + 8.0, LEFT + 16.0, y + 18.0), 5.0, CLAY); }
                State::Failed => pen.fill(mark, 11.0, SEAM),
                State::Waiting => pen.frame(mark, 11.0, LINE, 2.0),
            }
            pen.text(name, rect(LEFT + 38.0, y, RIGHT, y + 26.0), head(18.0, tone));
            let count = match (state, i) { (State::Waiting, _) => String::new(), (_, 1) => format!("{done}%"), _ if total == 0 => String::new(), _ => format!("{done} of {total}") };
            pen.text(&count, rect(LEFT, y + 2.0, RIGHT, y + 26.0), Style { align: DWRITE_TEXT_ALIGNMENT_TRAILING, ..body(14.0, DIM) });
            let note = ["Every file gets a place in the build folder. Your own stay as they are.", "The original program becomes a Windows program.", "The graphics part is compiled and tuned for your processor.", "Libraries go next to the program."][i];
            pen.text(note, rect(LEFT + 38.0, y + 26.0, RIGHT, y + 48.0), body(13.0, DIM));
        }
        let stopping = self.progress.cancel.load(Relaxed);
        pen.text("You can keep using the PC. The build runs at low priority.", rect(LEFT, 578.0, RIGHT - 160.0, 600.0), body(13.0, DIM));
        self.button(pen, rect(RIGHT - 130.0, 570.0, RIGHT, 608.0), if stopping { "Stopping…" } else { "Stop" }, Act::Cancel, !stopping, false);
    }

    fn paint_ready(&mut self, pen: &Pen) {
        pen.text("Options", rect(LEFT, 34.0, RIGHT, 64.0), head(19.0, CHALK));
        let o = self.options.clone();
        self.switch(pen, 66.0, "Disable all outgoing internet for the game", "Only this PC itself can be reached. Online features stop working.", Act::Internet, o.block_internet);
        self.switch(pen, 122.0, "Skip the intro videos", "Goes straight to the home screen.", Act::Intro, o.skip_intro);
        self.switch(pen, 178.0, "Render in 4K", "Sharper, and much heavier for the graphics card than 1080p.", Act::Resolution, o.full_resolution);
        self.switch(pen, 234.0, "Controller vibration", "Off makes every controller stay still.", Act::Vibration, o.vibration);
        let y = 298.0;
        pen.text("Monitor", rect(LEFT, y + 2.0, RIGHT - 160.0, y + 26.0), Style { weight: 600, ..body(15.0, CHALK) });
        let name = self.monitors.get(o.monitor as usize).cloned().unwrap_or("Main monitor".into());
        pen.text(&name, rect(LEFT, y + 24.0, RIGHT - 160.0, y + 46.0), body(13.0, DIM));
        self.button(pen, rect(RIGHT - 110.0, y + 4.0, RIGHT, y + 40.0), "Next", Act::Monitor, self.monitors.len() > 1, false);
        pen.line((LEFT, 362.0), (RIGHT, 362.0), LINE, 1.0);
        pen.text("Press F10 while playing for picture, sound, controls and more.", rect(LEFT, 374.0, RIGHT, 396.0), body(13.0, DIM));
        let built = engine::built_for(&self.output).unwrap_or_default();
        let now = self.machine().map(|m| m.march).unwrap_or_default();
        let line = if self.stale() { let with = engine::built_with(&self.output).map_or("an earlier version".into(), |v| format!("version {v}")); format!("Built with {with}. Use Files and build to bring it to {VERSION}.") } else if built == now || now.is_empty() { format!("Built for {built}") } else { format!("Built for {built}. Build again to tune it for this processor ({now}).") };
        pen.text(&line, rect(LEFT, 396.0, RIGHT, 418.0), body(13.0, DIM));
        pen.text(&short(&self.output, 80), rect(LEFT, 416.0, RIGHT, 438.0), body(13.0, DIM));
        let idle = self.running.is_none();
        self.button(pen, rect(LEFT, 456.0, LEFT + 150.0, 494.0), "Open folder", Act::Open, true, false);
        self.button(pen, rect(LEFT + 162.0, 456.0, LEFT + 352.0, 494.0), "Bring saves over", Act::Saves, idle, false);
        self.button(pen, rect(LEFT + 364.0, 456.0, RIGHT, 494.0), "Files and build", Act::Setup, idle, false);
        pen.text(&self.message.clone(), rect(LEFT, 566.0, RIGHT - 230.0, 660.0), Style { wrap: true, ..body(13.5, CHALK) });
        self.button(pen, rect(RIGHT - 210.0, 562.0, RIGHT, 622.0), if idle { "Play" } else { "Running" }, Act::Play, idle && !built.is_empty(), true);
    }
}

thread_local! {
    static ANGLE: RefCell<f32> = const { RefCell::new(0.0) };
    static APP: RefCell<Option<Shell>> = const { RefCell::new(None) };
}

struct Shell { app: App, fonts: Fonts, target: Option<ID2D1HwndRenderTarget>, closing: bool }

const ASK: u32 = WM_APP + 1;

fn pick_folder(owner: HWND, title: &str) -> Option<PathBuf> {
    unsafe {
        let dialog: IFileOpenDialog = CoCreateInstance(&FileOpenDialog, None, CLSCTX_INPROC_SERVER).ok()?;
        let options = dialog.GetOptions().ok()?;
        dialog.SetOptions(options | FOS_PICKFOLDERS | FOS_FORCEFILESYSTEM).ok()?;
        dialog.SetTitle(&HSTRING::from(title)).ok()?;
        dialog.Show(Some(owner)).ok()?;
        let name = dialog.GetResult().ok()?.GetDisplayName(SIGDN_FILESYSPATH).ok()?;
        let path = name.to_string().ok();
        CoTaskMemFree(Some(name.0.cast()));
        path.map(Into::into)
    }
}

fn with<T>(work: impl FnOnce(&mut Shell) -> T) -> Option<T> { APP.with(|a| a.try_borrow_mut().ok().and_then(|mut a| a.as_mut().map(work))) }

fn paint(window: HWND) {
    with(|shell| unsafe {
        let mut area = RECT::default();
        let _ = GetClientRect(window, &mut area);
        let (width, height) = ((area.right - area.left) as u32, (area.bottom - area.top) as u32);
        if width == 0 || height == 0 { return; }
        let scale = GetDpiForWindow(window) as f32 / 96.0;
        if shell.target.is_none() {
            let kind = D2D1_RENDER_TARGET_PROPERTIES::default();
            let about = D2D1_HWND_RENDER_TARGET_PROPERTIES { hwnd: window, pixelSize: D2D_SIZE_U { width, height }, presentOptions: D2D1_PRESENT_OPTIONS_NONE };
            shell.target = shell.fonts.d2d.CreateHwndRenderTarget(&kind, &about).ok();
        }
        let Some(target) = shell.target.clone() else { return };
        let size = target.GetPixelSize();
        if (size.width, size.height) != (width, height) { let _ = target.Resize(&D2D_SIZE_U { width, height }); }
        target.SetDpi(96.0 * scale, 96.0 * scale);
        target.BeginDraw();
        let base: ID2D1RenderTarget = target.cast().unwrap();
        shell.app.paint(&base, &shell.fonts, scale, None);
        if target.EndDraw(None, None).is_err() { shell.target = None; }
    });
}

fn trigger(window: HWND, act: Act) { unsafe { let _ = PostMessageW(Some(window), ASK, WPARAM(act as usize), LPARAM(0)); } }

const ACTS: [Act; 17] = [Act::Folder, Act::Output, Act::Build, Act::Cancel, Act::Play, Act::Setup, Act::Open, Act::Saves, Act::Internet, Act::Intro, Act::Resolution, Act::Vibration, Act::Monitor, Act::Check, Act::Update, Act::Later, Act::Stop];

extern "system" fn on_message(window: HWND, message: u32, w: WPARAM, l: LPARAM) -> LRESULT {
    unsafe {
        let point = || { let scale = GetDpiForWindow(window) as f32 / 96.0; ((l.0 & 0xffff) as i16 as f32 / scale, (l.0 >> 16 & 0xffff) as i16 as f32 / scale) };
        match message {
            WM_PAINT => { paint(window); let _ = ValidateRect(Some(window), None); return LRESULT(0); }
            WM_ERASEBKGND => return LRESULT(1),
            WM_TIMER => {
                let quit = with(|s| { s.app.watch(window); s.closing && s.app.page != Page::Building && !s.app.update.busy() }).unwrap_or(false);
                if quit { let _ = DestroyWindow(window); return LRESULT(0); }
                if !IsIconic(window).as_bool() { paint(window); }
                // Smooth in front, thrifty behind other windows, asleep while the program has the screen.
                let running = with(|s| s.app.running.is_some()).unwrap_or(false);
                SetTimer(Some(window), 1, if IsIconic(window).as_bool() || running { 500 } else if GetForegroundWindow() == window { 15 } else { 50 }, None);
            }
            WM_MOUSEMOVE => {
                let (x, y) = point();
                with(|s| s.app.hover = s.app.at(x, y));
                let _ = TrackMouseEvent(&mut TRACKMOUSEEVENT { cbSize: std::mem::size_of::<TRACKMOUSEEVENT>() as u32, dwFlags: TME_LEAVE, hwndTrack: window, dwHoverTime: 0 });
            }
            0x02a3 => { with(|s| s.app.hover = None); }
            WM_SETCURSOR if l.0 & 0xffff == 1 => {
                let hand = with(|s| s.app.hover.is_some()).unwrap_or(false);
                if let Ok(cursor) = LoadCursorW(None, if hand { IDC_HAND } else { IDC_ARROW }) { SetCursor(Some(cursor)); }
                return LRESULT(1);
            }
            WM_LBUTTONDOWN => { let (x, y) = point(); with(|s| { s.app.pressed = s.app.at(x, y); s.app.keys = false; }); SetCapture(window); }
            WM_LBUTTONUP => {
                let _ = ReleaseCapture();
                let (x, y) = point();
                let act = with(|s| { let hit = s.app.at(x, y); let was = s.app.pressed.take(); if hit == was { hit } else { None } }).flatten();
                if let Some(act) = act { trigger(window, act); }
            }
            WM_KEYDOWN => match VIRTUAL_KEY(w.0 as u16) {
                VK_TAB | VK_DOWN | VK_UP | VK_LEFT | VK_RIGHT => { let key = VIRTUAL_KEY(w.0 as u16); let back = key == VK_UP || key == VK_LEFT || (key == VK_TAB && GetKeyState(VK_SHIFT.0 as i32) < 0); with(|s| s.app.step_focus(back)); }
                VK_RETURN | VK_SPACE => {
                    let act = with(|s| { s.app.keys = true; s.app.focus.filter(|f| s.app.regions.iter().any(|r| r.1 == *f && r.2)) }).flatten();
                    if let (Some(act), true) = (act, l.0 & 0x4000_0000 == 0) { trigger(window, act); }
                }
                _ => {}
            },
            ASK => {
                let act = ACTS[w.0.min(ACTS.len() - 1)];
                let enabled = with(|s| s.app.regions.iter().any(|r| r.1 == act && r.2)).unwrap_or(false);
                if !enabled { return LRESULT(0); }
                let title = match act { Act::Folder => "Choose the folder with your files", Act::Output => "Choose where the build goes", Act::Saves => "Choose the folder of an earlier build", _ => "" };
                let picked = if title.is_empty() { None } else { pick_folder(window, title) };
                if title.is_empty() || picked.is_some() { with(|s| s.app.act(act, picked, window)); }
            }
            WM_DPICHANGED => {
                let r = &*(l.0 as *const RECT);
                let _ = SetWindowPos(window, None, r.left, r.top, r.right - r.left, r.bottom - r.top, SWP_NOZORDER | SWP_NOACTIVATE);
            }
            WM_CLOSE => {
                // A build is stopped first, so nothing keeps working unseen.
                let wait = with(|s| { let building = s.app.page == Page::Building; if building { s.app.progress.cancel.store(true, Relaxed); }
                    // A download ends with the window; moving the files into place is finished first.
                    let moving = matches!(s.app.update.news(), News::Installing | News::Installed);
                    if s.app.update.busy() { s.app.update.cancel.store(true, Relaxed); }
                    s.closing |= building || moving; building || moving }).unwrap_or(false);
                if !wait { let _ = DestroyWindow(window); }
                return LRESULT(0);
            }
            WM_DESTROY => { PostQuitMessage(0); return LRESULT(0); }
            _ => return DefWindowProcW(window, message, w, l),
        }
        LRESULT(0)
    }
}

pub fn look_at_pc(app: &App) {
    let place = app.machine.clone();
    std::thread::spawn(move || { let machine = engine::inspect(); *place.lock().unwrap() = Some(machine); });
}

pub fn run(updated: bool) -> Result<()> {
    unsafe {
        CoInitializeEx(None, COINIT_APARTMENTTHREADED | COINIT_DISABLE_OLE1DDE).ok()?;
        let instance: HINSTANCE = GetModuleHandleW(None)?.into();
        let class = WNDCLASSW { lpfnWndProc: Some(on_message), hInstance: instance, lpszClassName: w!("RecompLauncher"), hIcon: LoadIconW(Some(instance), PCWSTR(1 as _)).unwrap_or_default(), ..Default::default() };
        RegisterClassW(&class);
        let style = WS_OVERLAPPED | WS_CAPTION | WS_SYSMENU | WS_MINIMIZEBOX;
        let dpi = GetDpiForSystem();
        let mut r = RECT { left: 0, top: 0, right: (WIDTH * dpi as f32 / 96.0) as i32, bottom: (HEIGHT * dpi as f32 / 96.0) as i32 };
        AdjustWindowRectExForDpi(&mut r, style, false, WINDOW_EX_STYLE(0), dpi)?;
        let (width, height) = (r.right - r.left, r.bottom - r.top);
        let (x, y) = ((GetSystemMetrics(SM_CXSCREEN) - width) / 2, ((GetSystemMetrics(SM_CYSCREEN) - height) / 2).max(0));
        let mut app = App::new();
        if updated { app.after_update(); }
        update::tidy(home());
        update::check(&app.update, false);
        look_at_pc(&app);
        APP.with(|a| *a.borrow_mut() = Some(Shell { app, fonts: Fonts::new().unwrap(), target: None, closing: false }));
        let window = CreateWindowExW(WINDOW_EX_STYLE(0), w!("RecompLauncher"), w!("Recomp Launcher"), style, x, y, width, height, None, None, Some(instance), None)?;
        let dark = BOOL(1);
        let _ = DwmSetWindowAttribute(window, DWMWA_USE_IMMERSIVE_DARK_MODE, (&dark as *const BOOL).cast(), 4);
        for (what, value) in [(DWMWA_CAPTION_COLOR, FIELD), (DWMWA_TEXT_COLOR, CHALK)] {
            let bgr = (value & 0xff) << 16 | value & 0xff00 | value >> 16;
            let _ = DwmSetWindowAttribute(window, what, (&bgr as *const u32).cast(), 4);
        }
        let _ = ShowWindow(window, SW_SHOW);
        SetTimer(Some(window), 1, 15, None);
        let mut message = MSG::default();
        while GetMessageW(&mut message, None, 0, 0).as_bool() { let _ = TranslateMessage(&message); DispatchMessageW(&message); }
    }
    Ok(())
}

/// Draws one page into a picture without a window, to look at it.
pub fn picture(file: &str, app: &mut App, scale: f32) -> Result<()> {
    use windows::Win32::Graphics::Imaging::*;
    unsafe {
        let _ = CoInitializeEx(None, COINIT_APARTMENTTHREADED);
        let fonts = Fonts::new()?;
        let factory: IWICImagingFactory = CoCreateInstance(&CLSID_WICImagingFactory, None, CLSCTX_INPROC_SERVER)?;
        let (width, height) = ((WIDTH * scale) as u32, (HEIGHT * scale) as u32);
        let bitmap = factory.CreateBitmap(width, height, &GUID_WICPixelFormat32bppPBGRA, WICBitmapCacheOnLoad)?;
        let target = fonts.d2d.CreateWicBitmapRenderTarget(&bitmap, &D2D1_RENDER_TARGET_PROPERTIES { dpiX: 96.0 * scale, dpiY: 96.0 * scale, ..Default::default() })?;
        target.BeginDraw();
        app.paint(&target, &fonts, scale, Some(1.9));
        target.EndDraw(None, None)?;
        let mut pixels = vec![0u8; (width * height * 4) as usize];
        bitmap.CopyPixels(std::ptr::null(), width * 4, &mut pixels)?;
        let _ = std::fs::write(file, win::bmp(width, height, &pixels));
    }
    Ok(())
}

/// The program's icon in the sizes Windows asks for.
pub fn icon(file: &str) {
    let ball = Ball::new();
    let sizes = [16usize, 24, 32, 48, 64, 256];
    let (mut head, mut data) = (vec![0u8, 0, 1, 0, sizes.len() as u8, 0], vec![]);
    for size in sizes {
        let (mut large, mut small) = (vec![], vec![0u8; size * size * 4]);
        let fine = if size < 128 { 8 } else { 2 };
        ball.draw(size * fine, 0.9, &mut large);
        for y in 0..size { for x in 0..size { for k in 0..4 {
            let sum: usize = (0..fine * fine).map(|i| large[((y * fine + i / fine) * size * fine + x * fine + i % fine) * 4 + k] as usize).sum();
            small[(y * size + x) * 4 + k] = (sum / (fine * fine)) as u8;
        } } }
        for p in small.chunks_exact_mut(4) { let a = p[3] as u32; if a > 0 { for k in 0..3 { p[k] = (p[k] as u32 * 255 / a).min(255) as u8; } } }
        let mut image = vec![];
        for value in [40u32, size as u32, size as u32 * 2, 1 | 32 << 16, 0, 0, 0, 0, 0, 0] { image.extend(value.to_le_bytes()); }
        for y in (0..size).rev() { image.extend(&small[y * size * 4..(y + 1) * size * 4]); }
        image.extend(vec![0u8; size.div_ceil(32) * 4 * size]);
        let offset = 6 + 16 * sizes.len() + data.len();
        head.extend([size as u8, size as u8, 0, 0, 1, 0, 32, 0]);
        head.extend((image.len() as u32).to_le_bytes());
        head.extend((offset as u32).to_le_bytes());
        data.extend(image);
    }
    head.extend(data);
    let _ = std::fs::write(file, head);
}
