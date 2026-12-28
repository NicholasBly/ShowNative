//! The few things asked of Windows itself.
use crate::engine::Machine;
use std::os::windows::ffi::OsStrExt;
use std::path::{Path, PathBuf};
use windows::core::PCWSTR;
use windows::Win32::Graphics::Dxgi::{CreateDXGIFactory1, IDXGIFactory1, DXGI_ADAPTER_FLAG_SOFTWARE};
use windows::Win32::Storage::FileSystem::{GetDiskFreeSpaceExW, GetVolumePathNameW};
use windows::Win32::System::SystemInformation::{GlobalMemoryStatusEx, MEMORYSTATUSEX};

pub fn wide(path: &Path) -> Vec<u16> { path.as_os_str().encode_wide().chain([0]).collect() }

pub fn graphics(machine: &mut Machine) {
    let mut memory = MEMORYSTATUSEX { dwLength: std::mem::size_of::<MEMORYSTATUSEX>() as u32, ..Default::default() };
    if unsafe { GlobalMemoryStatusEx(&mut memory) }.is_ok() { machine.ram_mb = memory.ullTotalPhys >> 20; }
    let system = std::env::var("SystemRoot").unwrap_or("C:\\Windows".into());
    machine.vulkan = Path::new(&system).join("System32/vulkan-1.dll").is_file();
    let Ok(factory) = (unsafe { CreateDXGIFactory1::<IDXGIFactory1>() }) else { return };
    for index in 0.. {
        let Ok(adapter) = (unsafe { factory.EnumAdapters1(index) }) else { break };
        let Ok(about) = (unsafe { adapter.GetDesc1() }) else { continue };
        if about.Flags & DXGI_ADAPTER_FLAG_SOFTWARE.0 as u32 != 0 { continue; }
        let memory = (about.DedicatedVideoMemory as u64) >> 20;
        if machine.gpu.is_empty() || memory > machine.vram_mb {
            machine.gpu = String::from_utf16_lossy(&about.Description).trim_end_matches('\0').trim().into();
            machine.vram_mb = memory;
            machine.nvidia = about.VendorId == 0x10de;
        }
    }
}

/// The nearest folder of a path that exists.
fn existing(path: &Path) -> PathBuf {
    let path = std::path::absolute(path).unwrap_or(path.into());
    path.ancestors().find(|p| p.is_dir()).unwrap_or(&path).into()
}

fn volume(path: &Path) -> Vec<u16> {
    let mut name = vec![0u16; 512];
    let _ = unsafe { GetVolumePathNameW(PCWSTR(wide(&existing(path)).as_ptr()), &mut name) };
    name
}

pub fn same_volume(a: &Path, b: &Path) -> bool {
    let (a, b) = (volume(a), volume(b));
    a[0] != 0 && a == b
}

/// Makes a folder that points to another folder on this PC. Needs no special rights, and may lead to another drive.
/// The target is a full path as Windows gives it (\\?\C:\...).
pub fn link_folder(target: &Path, link: &Path) -> std::io::Result<()> {
    use std::os::windows::{fs::OpenOptionsExt, io::AsRawHandle};
    #[link(name = "kernel32")]
    extern "system" {
        fn DeviceIoControl(file: *mut std::ffi::c_void, code: u32, input: *const u8, input_size: u32, output: *mut u8, output_size: u32, returned: *mut u32, overlapped: *mut u8) -> i32;
    }
    let full = target.to_string_lossy().into_owned();
    let Some(plain) = full.strip_prefix("\\\\?\\").filter(|p| p.as_bytes().get(1) == Some(&b':')) else {
        return Err(std::io::Error::other("not a folder of a local drive"));
    };
    let (real, shown): (Vec<u16>, Vec<u16>) = (format!("\\??\\{plain}").encode_utf16().collect(), plain.encode_utf16().collect());
    let (a, b) = (real.len() as u16 * 2, shown.len() as u16 * 2);
    let mut data = 0xA000_0003u32.to_le_bytes().to_vec(); // a mount point
    for value in [8 + a + 2 + b + 2, 0, 0, a, a + 2, b] { data.extend(value.to_le_bytes()); }
    for part in [real, shown] { for unit in part.into_iter().chain([0]) { data.extend(unit.to_le_bytes()); } }
    std::fs::create_dir(link)?;
    // 0x02000000 opens a folder, 0x00200000 the link itself
    let made = std::fs::OpenOptions::new().write(true).custom_flags(0x0220_0000).open(link).and_then(|folder| {
        let mut returned = 0;
        let done = unsafe { DeviceIoControl(folder.as_raw_handle().cast(), 0x0009_00A4, data.as_ptr(), data.len() as u32, std::ptr::null_mut(), 0, &mut returned, std::ptr::null_mut()) };
        if done == 0 { Err(std::io::Error::last_os_error()) } else { Ok(()) }
    });
    if made.is_err() { let _ = std::fs::remove_dir(link); }
    made
}

pub fn free_space(path: &Path) -> u64 {
    let mut free = 0u64;
    let _ = unsafe { GetDiskFreeSpaceExW(PCWSTR(wide(&existing(path)).as_ptr()), Some(&mut free), None, None) };
    free
}

/// Names of the monitors in the order the program counts them: the main one first.
pub fn monitors() -> Vec<String> {
    use windows::core::BOOL;
    use windows::Win32::Foundation::{LPARAM, RECT};
    use windows::Win32::Graphics::Gdi::*;
    extern "system" fn each(monitor: HMONITOR, _: HDC, _: *mut RECT, list: LPARAM) -> BOOL {
        unsafe {
            let list = &mut *(list.0 as *mut Vec<(bool, String)>);
            let mut about = MONITORINFOEXW::default();
            about.monitorInfo.cbSize = std::mem::size_of::<MONITORINFOEXW>() as u32;
            if GetMonitorInfoW(monitor, (&mut about as *mut MONITORINFOEXW).cast()).as_bool() {
                let r = about.monitorInfo.rcMonitor;
                let main = about.monitorInfo.dwFlags & 1 != 0;
                let mut device = DISPLAY_DEVICEW { cb: std::mem::size_of::<DISPLAY_DEVICEW>() as u32, ..Default::default() };
                let mut name = String::new();
                if EnumDisplayDevicesW(PCWSTR(about.szDevice.as_ptr()), 0, &mut device, 0).as_bool() { name = String::from_utf16_lossy(&device.DeviceString).trim_end_matches('\0').into(); }
                let name = if name.is_empty() || name.starts_with("Generic") { "Monitor".to_string() } else { name };
                list.push((main, format!("{name}, {}×{}{}", r.right - r.left, r.bottom - r.top, if main { ", main" } else { "" })));
            }
        }
        BOOL(1)
    }
    let mut list: Vec<(bool, String)> = vec![];
    let _ = unsafe { EnumDisplayMonitors(None, None, Some(each), LPARAM(&mut list as *mut _ as isize)) };
    list.sort_by_key(|m| !m.0);
    list.into_iter().map(|m| m.1).collect()
}

pub fn bmp(width: u32, height: u32, pixels: &[u8]) -> Vec<u8> {
    let mut out = b"BM".to_vec();
    out.extend((54 + pixels.len() as u32).to_le_bytes());
    for value in [0u32, 54, 40, width, height.wrapping_neg(), 1 | 32 << 16, 0, pixels.len() as u32, 0, 0, 0, 0] { out.extend(value.to_le_bytes()); }
    out.extend(pixels);
    out
}
