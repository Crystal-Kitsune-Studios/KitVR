//! Reader for the SteamVR frame ring.
//!
//! On Linux SteamVR cannot hand frames to an OpenVR driver, so the Vulkan layer in `linux/vklayer`
//! copies every presented swapchain image into a POSIX shared memory ring. On Windows the KitVR
//! driver receives the compositor's backbuffer through `IVRVirtualDisplay` and publishes it into a
//! named section (`Local\\<name>`) with the same layout. Either way the server streams it as
//! rawvideo. The layout is documented in `linux/README.md`.

use std::io;
use std::sync::atomic::{AtomicU64, Ordering};
use std::sync::Arc;

/// Shared memory name, also overridable with `KITVR_STEAMVR_SHM` on both sides.
pub const DEFAULT_NAME: &str = "kitvr-steamvr";

const MAGIC: u32 = 0x4B56_5246; // "KVRF"
const LEGACY_VERSION: u32 = 1;
const LOCKED_VERSION: u32 = 2;
const HEADER_BYTES: usize = 48;
const FRAME_ID_OFFSET: usize = 32;

pub const FORMAT_BGRA8: u32 = 0;
pub const FORMAT_RGBA8: u32 = 1;
pub const FORMAT_X2RGB10: u32 = 2;
pub const FORMAT_X2BGR10: u32 = 3;

/// A mapped view of the shared memory ring.
#[derive(Debug)]
pub struct SteamVrRing {
    mapping: Mapping,
    name: String,
    width: u32,
    height: u32,
    format: u32,
    last_frame: AtomicU64,
}

// The mapping is owned by this struct and is only ever read after construction.
unsafe impl Send for SteamVrRing {}
unsafe impl Sync for SteamVrRing {}

/// A read-only mapping of the ring. `len` is the number of readable bytes from `base`.
#[derive(Debug)]
struct Mapping {
    base: *mut u8,
    len: usize,
    #[cfg(unix)]
    file: std::fs::File,
    #[cfg(unix)]
    lock: std::sync::Mutex<()>,
    #[cfg(windows)]
    handle: windows_sys::Win32::Foundation::HANDLE,
    #[cfg(windows)]
    mutex: windows_sys::Win32::Foundation::HANDLE,
}

#[cfg(unix)]
impl Mapping {
    fn open(name: &str) -> io::Result<Self> {
        use std::ffi::CString;
        use std::os::fd::FromRawFd;
        // Overridable so a sandboxed server (for example a Flatpak) can be pointed at a directory
        // both sandboxes can see.
        let directory = std::env::var("KITVR_STEAMVR_SHM_DIR")
            .ok()
            .filter(|value| !value.is_empty())
            .unwrap_or_else(|| "/dev/shm".to_string());
        let full_path = format!("{directory}/{name}");
        let path = CString::new(full_path.clone())
            .map_err(|_| io::Error::other("invalid SteamVR shared memory name"))?;
        let fd = unsafe { libc::open(path.as_ptr(), libc::O_RDONLY | libc::O_CLOEXEC) };
        if fd < 0 {
            return Err(io::Error::new(
                io::ErrorKind::NotFound,
                format!(
                    "no SteamVR frame ring at {full_path}. Start SteamVR with the KitVR layer \
                     installed, or set KITVR_STEAMVR_SHM and KITVR_STEAMVR_SHM_DIR to match the layer."
                ),
            ));
        }
        let file = unsafe { std::fs::File::from_raw_fd(fd) };
        let mut stat: libc::stat = unsafe { std::mem::zeroed() };
        if unsafe { libc::fstat(fd, &mut stat) } != 0 {
            return Err(io::Error::last_os_error());
        }
        let len = stat.st_size.max(0) as usize;
        if len < HEADER_BYTES {
            return Err(io::Error::other(
                "SteamVR frame ring is smaller than its header; the layer may not have started",
            ));
        }
        let mapped = unsafe {
            libc::mmap(std::ptr::null_mut(), len, libc::PROT_READ, libc::MAP_SHARED, fd, 0)
        };
        if mapped == libc::MAP_FAILED {
            return Err(io::Error::last_os_error());
        }
        Ok(Self { base: mapped as *mut u8, len, file, lock: std::sync::Mutex::new(()) })
    }

    fn lock_shared(&self) -> io::Result<MappingLock<'_>> {
        use std::os::fd::AsRawFd;
        let guard = self.lock.lock().map_err(|_| io::Error::other("SteamVR ring lock poisoned"))?;
        let fd = self.file.as_raw_fd();
        loop {
            if unsafe { libc::flock(fd, libc::LOCK_SH) } == 0 {
                return Ok(MappingLock { fd, _guard: guard });
            }
            let error = io::Error::last_os_error();
            if error.kind() != io::ErrorKind::Interrupted {
                return Err(error);
            }
        }
    }
}

#[cfg(unix)]
struct MappingLock<'a> {
    fd: std::os::fd::RawFd,
    _guard: std::sync::MutexGuard<'a, ()>,
}

#[cfg(unix)]
impl Drop for MappingLock<'_> {
    fn drop(&mut self) {
        if unsafe { libc::flock(self.fd, libc::LOCK_UN) } != 0 {
            eprintln!("could not unlock SteamVR frame ring: {}", io::Error::last_os_error());
        }
    }
}

#[cfg(unix)]
impl Drop for Mapping {
    fn drop(&mut self) {
        unsafe {
            libc::munmap(self.base as *mut libc::c_void, self.len);
        }
    }
}

#[cfg(windows)]
impl Mapping {
    fn open(name: &str) -> io::Result<Self> {
        use windows_sys::Win32::Foundation::{CloseHandle, GetLastError, ERROR_FILE_NOT_FOUND};
        use windows_sys::Win32::System::Memory::{
            MapViewOfFile, OpenFileMappingW, UnmapViewOfFile, VirtualQuery, FILE_MAP_READ,
            MEMORY_BASIC_INFORMATION, MEMORY_MAPPED_VIEW_ADDRESS,
        };
        use windows_sys::Win32::System::Threading::{
            OpenMutexW, MUTEX_MODIFY_STATE, SYNCHRONIZATION_SYNCHRONIZE,
        };
        let full_name = if name.contains('\\') { name.to_string() } else { format!("Local\\{name}") };
        let wide: Vec<u16> = full_name.encode_utf16().chain(std::iter::once(0)).collect();
        let handle = unsafe { OpenFileMappingW(FILE_MAP_READ, 0, wide.as_ptr()) };
        if handle.is_null() {
            return Err(io::Error::new(
                io::ErrorKind::NotFound,
                format!(
                    "no SteamVR frame ring named {full_name}. Register the KitVR driver with \
                     vrpathreg and start SteamVR, or set KITVR_STEAMVR_SHM to match the driver."
                ),
            ));
        }
        let view = unsafe { MapViewOfFile(handle, FILE_MAP_READ, 0, 0, 0) };
        if view.Value.is_null() {
            let error = io::Error::last_os_error();
            unsafe { CloseHandle(handle) };
            return Err(error);
        }
        let mutex_name: Vec<u16> = format!("{full_name}.mutex").encode_utf16()
            .chain(std::iter::once(0)).collect();
        let mutex = unsafe {
            OpenMutexW(MUTEX_MODIFY_STATE | SYNCHRONIZATION_SYNCHRONIZE, 0, mutex_name.as_ptr())
        };
        if mutex.is_null() && unsafe { GetLastError() } != ERROR_FILE_NOT_FOUND {
            let error = io::Error::last_os_error();
            unsafe {
                UnmapViewOfFile(MEMORY_MAPPED_VIEW_ADDRESS { Value: view.Value });
                CloseHandle(handle);
            }
            return Err(error);
        }
        // The driver reserves a large section and commits pages as frames grow, so the readable
        // size is the committed region at the start of the view.
        let mut info: MEMORY_BASIC_INFORMATION = unsafe { std::mem::zeroed() };
        let queried = unsafe {
            VirtualQuery(view.Value, &mut info, std::mem::size_of::<MEMORY_BASIC_INFORMATION>())
        };
        const MEM_COMMIT: u32 = 0x1000;
        if queried == 0 || info.State != MEM_COMMIT {
            unsafe {
                UnmapViewOfFile(MEMORY_MAPPED_VIEW_ADDRESS { Value: view.Value });
                CloseHandle(handle);
                if !mutex.is_null() { CloseHandle(mutex); }
            }
            return Err(io::Error::other(
                "SteamVR frame ring is not ready yet; the driver has not published a frame",
            ));
        }
        Ok(Self { base: view.Value as *mut u8, len: info.RegionSize, handle, mutex })
    }

    fn lock_shared(&self) -> io::Result<MappingLock<'_>> {
        use windows_sys::Win32::Foundation::{WAIT_ABANDONED, WAIT_OBJECT_0, WAIT_TIMEOUT};
        use windows_sys::Win32::System::Threading::{ReleaseMutex, WaitForSingleObject};
        if self.mutex.is_null() {
            return Ok(MappingLock { mapping: self, locked: false });
        }
        match unsafe { WaitForSingleObject(self.mutex, 1000) } {
            WAIT_OBJECT_0 => Ok(MappingLock { mapping: self, locked: true }),
            WAIT_ABANDONED => {
                unsafe { ReleaseMutex(self.mutex) };
                Err(io::Error::other("SteamVR frame writer exited while publishing"))
            }
            WAIT_TIMEOUT => Err(io::Error::new(io::ErrorKind::TimedOut, "SteamVR frame ring lock timed out")),
            _ => Err(io::Error::last_os_error()),
        }
    }
}

#[cfg(windows)]
struct MappingLock<'a> {
    mapping: &'a Mapping,
    locked: bool,
}

#[cfg(windows)]
impl Drop for MappingLock<'_> {
    fn drop(&mut self) {
        if self.locked && unsafe { windows_sys::Win32::System::Threading::ReleaseMutex(self.mapping.mutex) } == 0 {
            eprintln!("could not unlock SteamVR frame ring: {}", io::Error::last_os_error());
        }
    }
}

#[cfg(windows)]
impl Drop for Mapping {
    fn drop(&mut self) {
        use windows_sys::Win32::Foundation::CloseHandle;
        use windows_sys::Win32::System::Memory::{UnmapViewOfFile, MEMORY_MAPPED_VIEW_ADDRESS};
        unsafe {
            UnmapViewOfFile(MEMORY_MAPPED_VIEW_ADDRESS { Value: self.base as *mut core::ffi::c_void });
            CloseHandle(self.handle);
            if !self.mutex.is_null() { CloseHandle(self.mutex); }
        }
    }
}

fn read_u32(base: *const u8, offset: usize) -> u32 {
    unsafe { std::ptr::read_unaligned(base.add(offset) as *const u32) }
}

fn valid_geometry(width: u32, height: u32, stride: u32, payload: u32) -> bool {
    width > 0 && height > 0 && width.checked_mul(4) == Some(stride)
        && stride.checked_mul(height) == Some(payload)
}

#[cfg(test)]
mod geometry_tests {
    use super::valid_geometry;

    #[test]
    fn rejects_incomplete_and_overflowing_frames() {
        assert!(valid_geometry(2, 2, 8, 16));
        assert!(!valid_geometry(2, 2, 8, 8));
        assert!(!valid_geometry(2, 2, 4, 8));
        assert!(!valid_geometry(u32::MAX, 1, 0, 0));
        assert!(!valid_geometry(1, u32::MAX, 4, 0));
    }
}

impl SteamVrRing {
    /// Maps the ring published by the layer. Fails when SteamVR is not running or the layer is not
    /// installed, which is the common case and worth a clear message.
    pub fn open(name: &str) -> io::Result<Arc<Self>> {
        let mapping = Mapping::open(name)?;
        let base = mapping.base;
        let len = mapping.len;
        let lock = mapping.lock_shared()?;
        if len < HEADER_BYTES {
            return Err(io::Error::other(
                "SteamVR frame ring is smaller than its header; the producer may not have started",
            ));
        }
        // Dropping `mapping` on an early return unmaps it.
        let fail = io::Error::other;

        if read_u32(base, 0) != MAGIC {
            return Err(fail("SteamVR frame ring has the wrong magic number".to_string()));
        }
        let version = read_u32(base, 4);
        let supported = version == LEGACY_VERSION || version == LOCKED_VERSION;
        #[cfg(windows)]
        if version == LOCKED_VERSION && mapping.mutex.is_null() {
            return Err(fail("SteamVR frame ring mutex is missing".to_string()));
        }
        if !supported {
            return Err(fail(format!(
                "SteamVR frame ring version {version} is not supported"
            )));
        }
        if version == LEGACY_VERSION {
            eprintln!("SteamVR capture uses the legacy unsynchronized frame ring; update the capture component to avoid torn frames");
        }
        let width = read_u32(base, 8);
        let height = read_u32(base, 12);
        let format = read_u32(base, 16);
        let stride = read_u32(base, 20);
        let payload = read_u32(base, 24);
        if ![FORMAT_BGRA8, FORMAT_RGBA8, FORMAT_X2RGB10, FORMAT_X2BGR10].contains(&format) {
            return Err(fail(format!("unsupported SteamVR frame format {format}")));
        }
        if !valid_geometry(width, height, stride, payload) {
            return Err(fail("SteamVR frame ring has invalid or incomplete frame geometry".to_string()));
        }
        if HEADER_BYTES + payload as usize > len {
            return Err(fail("SteamVR frame ring is smaller than its payload".to_string()));
        }

        drop(lock);
        Ok(Arc::new(Self {
            mapping,
            name: name.to_string(),
            width,
            height,
            format,
            last_frame: AtomicU64::new(0),
        }))
    }

    pub fn reopen(&self) -> io::Result<Arc<Self>> {
        Self::open(&self.name)
    }

    pub fn width(&self) -> u32 {
        self.width
    }

    pub fn height(&self) -> u32 {
        self.height
    }

    /// ffmpeg pixel format name for the captured image.
    pub fn pixel_format(&self) -> &'static str {
        match self.format {
            FORMAT_RGBA8 => "rgba",
            FORMAT_X2RGB10 => "x2rgb10le",
            FORMAT_X2BGR10 => "x2bgr10le",
            _ => "bgra",
        }
    }

    /// Copies the newest frame into `out` when it is newer than the previous call.
    pub fn read_frame(&self, out: &mut Vec<u8>) -> io::Result<bool> {
        let _lock = self.mapping.lock_shared()?;
        let id = unsafe {
            (*(self.mapping.base.add(FRAME_ID_OFFSET) as *const AtomicU64)).load(Ordering::Acquire)
        };
        if id == 0 || id == self.last_frame.load(Ordering::Relaxed) {
            return Ok(false);
        }
        // The encoder must be restarted with the new geometry rather than fed mixed-sized frames.
        let payload = read_u32(self.mapping.base, 24) as usize;
        if read_u32(self.mapping.base, 8) != self.width
            || read_u32(self.mapping.base, 12) != self.height
            || read_u32(self.mapping.base, 16) != self.format
            || !valid_geometry(self.width, self.height, read_u32(self.mapping.base, 20), payload as u32)
            || HEADER_BYTES + payload > self.mapping.len
        {
            return Err(io::Error::new(io::ErrorKind::InvalidData,
                format!("SteamVR frame geometry changed or became invalid (was {}x{}); reconnecting",
                    self.width, self.height)));
        }
        let pixels = unsafe { std::slice::from_raw_parts(self.mapping.base.add(HEADER_BYTES), payload) };
        out.clear();
        out.extend_from_slice(pixels);
        self.last_frame.store(id, Ordering::Relaxed);
        Ok(true)
    }
}

#[cfg(all(test, target_os = "linux"))]
mod linux_tests {
    use super::*;
    use std::os::fd::AsRawFd;
    use std::sync::mpsc;
    use std::time::Duration;

    #[test]
    fn waits_for_writer_before_copying_frame() {
        let name = format!("kitvr-ring-lock-test-{}", std::process::id());
        let path = std::path::Path::new("/dev/shm").join(&name);
        let file = std::fs::OpenOptions::new().read(true).write(true).create_new(true).open(&path).unwrap();
        let len = HEADER_BYTES + 16;
        file.set_len(len as u64).unwrap();
        let mapped = unsafe {
            libc::mmap(std::ptr::null_mut(), len, libc::PROT_READ | libc::PROT_WRITE,
                       libc::MAP_SHARED, file.as_raw_fd(), 0)
        };
        assert_ne!(mapped, libc::MAP_FAILED);
        let base = mapped as *mut u8;
        for (i, value) in [MAGIC, LOCKED_VERSION, 2, 2, FORMAT_BGRA8, 8, 16, 0].iter().enumerate() {
            unsafe { std::ptr::write_unaligned(base.add(i * 4) as *mut u32, *value) };
        }
        let ring = SteamVrRing::open(&name).unwrap();
        assert_eq!(unsafe { libc::flock(file.as_raw_fd(), libc::LOCK_EX) }, 0);
        unsafe {
            std::ptr::write_bytes(base.add(HEADER_BYTES), 0x11, 8);
            (*(base.add(FRAME_ID_OFFSET) as *const AtomicU64)).store(1, Ordering::Release);
        }
        let (tx, rx) = mpsc::channel();
        let reader = std::thread::spawn(move || {
            let mut frame = Vec::new();
            let read = ring.read_frame(&mut frame).unwrap();
            tx.send((read, frame)).unwrap();
        });
        let early = rx.recv_timeout(Duration::from_millis(100));
        unsafe { std::ptr::write_bytes(base.add(HEADER_BYTES + 8), 0x11, 8) };
        assert_eq!(unsafe { libc::flock(file.as_raw_fd(), libc::LOCK_UN) }, 0);
        let result = if early.is_ok() { early.unwrap() } else { rx.recv_timeout(Duration::from_secs(2)).unwrap() };
        reader.join().unwrap();
        unsafe { libc::munmap(mapped, len) };
        std::fs::remove_file(path).unwrap();
        assert_eq!(result, (true, vec![0x11; 16]));
    }

    #[test]
    fn reconnect_can_open_changed_geometry() {
        let name = format!("kitvr-ring-resize-test-{}", std::process::id());
        let path = std::path::Path::new("/dev/shm").join(&name);
        let file = std::fs::OpenOptions::new().read(true).write(true).create_new(true).open(&path).unwrap();
        let len = HEADER_BYTES + 32;
        file.set_len(len as u64).unwrap();
        let mapped = unsafe {
            libc::mmap(std::ptr::null_mut(), len, libc::PROT_READ | libc::PROT_WRITE,
                       libc::MAP_SHARED, file.as_raw_fd(), 0)
        };
        assert_ne!(mapped, libc::MAP_FAILED);
        let base = mapped as *mut u8;
        for (i, value) in [MAGIC, LOCKED_VERSION, 2, 2, FORMAT_BGRA8, 8, 16, 0].iter().enumerate() {
            unsafe { std::ptr::write_unaligned(base.add(i * 4) as *mut u32, *value) };
        }
        let ring = SteamVrRing::open(&name).unwrap();
        unsafe {
            std::ptr::write_unaligned(base.add(8) as *mut u32, 4);
            std::ptr::write_unaligned(base.add(20) as *mut u32, 16);
            std::ptr::write_unaligned(base.add(24) as *mut u32, 32);
            (*(base.add(FRAME_ID_OFFSET) as *const AtomicU64)).store(1, Ordering::Release);
        }
        assert_eq!(ring.read_frame(&mut Vec::new()).unwrap_err().kind(), io::ErrorKind::InvalidData);
        let reopened = ring.reopen().unwrap();
        assert_eq!((reopened.width(), reopened.height()), (4, 2));
        assert!(reopened.read_frame(&mut Vec::new()).unwrap());
        drop(reopened);
        drop(ring);
        unsafe { libc::munmap(mapped, len) };
        std::fs::remove_file(path).unwrap();
    }
}

#[cfg(all(test, windows))]
mod tests {
    use super::*;
    use std::sync::mpsc;
    use std::time::Duration;
    use windows_sys::Win32::Foundation::{CloseHandle, INVALID_HANDLE_VALUE};
    use windows_sys::Win32::System::Memory::{
        CreateFileMappingW, MapViewOfFile, UnmapViewOfFile, VirtualAlloc, FILE_MAP_WRITE,
        MEM_COMMIT, PAGE_READWRITE, SEC_RESERVE,
    };
    use windows_sys::Win32::System::Threading::{CreateMutexW, ReleaseMutex, WaitForSingleObject};

    // Mirrors the driver's FrameRing: a reserved section with only the frame's pages committed.
    #[test]
    fn reads_frames_from_a_driver_style_section() {
        let name = "kitvr-steamvr-reader-test";
        let wide: Vec<u16> = format!("Local\\{name}").encode_utf16().chain(std::iter::once(0)).collect();
        let reserve: u32 = 64 << 20;
        let section = unsafe {
            CreateFileMappingW(INVALID_HANDLE_VALUE, std::ptr::null(), PAGE_READWRITE | SEC_RESERVE, 0, reserve, wide.as_ptr())
        };
        assert!(!section.is_null());
        let view = unsafe { MapViewOfFile(section, FILE_MAP_WRITE, 0, 0, 0) };
        assert!(!view.Value.is_null());
        let base = view.Value as *mut u8;
        let (width, height) = (4u32, 2u32);
        let payload = width * height * 4;
        let used = HEADER_BYTES + payload as usize;
        assert!(!unsafe { VirtualAlloc(view.Value, used, MEM_COMMIT, PAGE_READWRITE) }.is_null());
        let header = [MAGIC, LEGACY_VERSION, width, height, FORMAT_RGBA8, width * 4, payload, 0];
        for (i, value) in header.iter().enumerate() {
            unsafe { std::ptr::write_unaligned(base.add(i * 4) as *mut u32, *value) };
        }
        for i in 0..payload as usize {
            unsafe { *base.add(HEADER_BYTES + i) = i as u8 };
        }

        let ring = SteamVrRing::open(name).expect("open ring");
        assert_eq!((ring.width(), ring.height(), ring.pixel_format()), (4, 2, "rgba"));
        let mut frame = Vec::new();
        assert!(!ring.read_frame(&mut frame).unwrap(), "frame id 0 means nothing published yet");
        unsafe { (*(base.add(FRAME_ID_OFFSET) as *const AtomicU64)).store(1, Ordering::Release) };
        assert!(ring.read_frame(&mut frame).unwrap());
        assert_eq!(frame, (0..payload as u8).collect::<Vec<_>>());
        assert!(!ring.read_frame(&mut frame).unwrap(), "the same frame is not returned twice");

        drop(ring);
        unsafe {
            UnmapViewOfFile(view);
            CloseHandle(section);
        }
    }

    #[test]
    fn missing_section_is_not_found() {
        let error = SteamVrRing::open("kitvr-steamvr-does-not-exist").unwrap_err();
        assert_eq!(error.kind(), io::ErrorKind::NotFound);
    }

    #[test]
    fn waits_for_windows_writer_before_copying_frame() {
        let name = format!("kitvr-windows-lock-test-{}", std::process::id());
        let wide: Vec<u16> = format!("Local\\{name}").encode_utf16().chain(Some(0)).collect();
        let mutex_wide: Vec<u16> = format!("Local\\{name}.mutex").encode_utf16().chain(Some(0)).collect();
        let mutex = unsafe { CreateMutexW(std::ptr::null(), 0, mutex_wide.as_ptr()) };
        assert!(!mutex.is_null());
        let section = unsafe {
            CreateFileMappingW(INVALID_HANDLE_VALUE, std::ptr::null(), PAGE_READWRITE | SEC_RESERVE, 0, 65536, wide.as_ptr())
        };
        assert!(!section.is_null());
        let view = unsafe { MapViewOfFile(section, FILE_MAP_WRITE, 0, 0, 0) };
        assert!(!view.Value.is_null());
        assert!(!unsafe { VirtualAlloc(view.Value, HEADER_BYTES + 16, MEM_COMMIT, PAGE_READWRITE) }.is_null());
        let base = view.Value as *mut u8;
        for (i, value) in [MAGIC, LOCKED_VERSION, 2, 2, FORMAT_BGRA8, 8, 16, 0].iter().enumerate() {
            unsafe { std::ptr::write_unaligned(base.add(i * 4) as *mut u32, *value) };
        }
        let ring = SteamVrRing::open(&name).unwrap();
        assert_eq!(unsafe { WaitForSingleObject(mutex, 1000) }, windows_sys::Win32::Foundation::WAIT_OBJECT_0);
        unsafe {
            std::ptr::write_bytes(base.add(HEADER_BYTES), 0x11, 8);
            (*(base.add(FRAME_ID_OFFSET) as *const AtomicU64)).store(1, Ordering::Release);
        }
        let (tx, rx) = mpsc::channel();
        let reader = std::thread::spawn(move || {
            let mut frame = Vec::new();
            let read = ring.read_frame(&mut frame).unwrap();
            tx.send((read, frame)).unwrap();
        });
        let early = rx.recv_timeout(Duration::from_millis(100));
        unsafe { std::ptr::write_bytes(base.add(HEADER_BYTES + 8), 0x11, 8) };
        assert_ne!(unsafe { ReleaseMutex(mutex) }, 0);
        let result = if early.is_ok() { early.unwrap() } else { rx.recv_timeout(Duration::from_secs(2)).unwrap() };
        reader.join().unwrap();
        assert_eq!(result, (true, vec![0x11; 16]));
        unsafe {
            UnmapViewOfFile(view);
            CloseHandle(section);
            CloseHandle(mutex);
        }
    }
}
