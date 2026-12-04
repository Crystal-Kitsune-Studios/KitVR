use std::io;
use std::path::PathBuf;

#[derive(Clone, Debug)]
pub struct Application {
    pub name: String,
    pub path: PathBuf,
}

#[cfg(target_os = "linux")]
fn parse_entry(text: &str, desktops: &[&str]) -> Option<String> {
    let mut in_entry = false;
    let mut name = None;
    let mut application = false;
    let mut hidden = false;
    let mut only_show = None;
    let mut not_show = None;
    for line in text.lines().map(str::trim) {
        if line.starts_with('[') && line.ends_with(']') {
            in_entry = line == "[Desktop Entry]";
            continue;
        }
        if !in_entry || line.starts_with('#') {
            continue;
        }
        let Some((key, value)) = line.split_once('=') else { continue };
        match key {
            "Name" if !value.trim().is_empty() => name = Some(value.trim().to_string()),
            "Type" => application = value.trim() == "Application",
            "Hidden" | "NoDisplay" if value.trim().eq_ignore_ascii_case("true") => hidden = true,
            "OnlyShowIn" => only_show = Some(value),
            "NotShowIn" => not_show = Some(value),
            _ => {}
        }
    }
    let matches = |value: &str| value.split(';').any(|entry| desktops.contains(&entry));
    if !application || hidden || only_show.is_some_and(|v| !matches(v)) ||
        not_show.is_some_and(matches) {
        return None;
    }
    name
}

#[cfg(target_os = "linux")]
pub fn list() -> io::Result<Vec<Application>> {
    use std::collections::HashSet;
    use std::path::{Path, PathBuf};

    fn scan(dir: &Path, prefix: &str, entries: &mut Vec<(String, PathBuf)>) -> io::Result<()> {
        let children = match std::fs::read_dir(dir) {
            Ok(children) => children,
            Err(error) if error.kind() == io::ErrorKind::NotFound => return Ok(()),
            Err(error) => return Err(error),
        };
        for child in children {
            let child = child?;
            let file_type = child.file_type()?;
            let name = child.file_name();
            let name = name.to_string_lossy();
            let id = format!("{prefix}{name}");
            if file_type.is_dir() {
                scan(&child.path(), &format!("{id}-"), entries)?;
            } else if (file_type.is_file() || file_type.is_symlink()) && name.ends_with(".desktop") {
                entries.push((id, child.path()));
            }
        }
        Ok(())
    }

    if std::path::Path::new("/.flatpak-info").exists() {
        return Err(io::Error::new(io::ErrorKind::Unsupported,
            "The application menu cannot launch host applications from Flatpak"));
    }
    let home = std::env::var_os("XDG_DATA_HOME").filter(|v| !v.is_empty())
        .map(PathBuf::from)
        .or_else(|| std::env::var_os("HOME").map(|v| PathBuf::from(v).join(".local/share")));
    let mut dirs: Vec<PathBuf> = home.into_iter().collect();
    let system_dirs = std::env::var_os("XDG_DATA_DIRS")
        .filter(|v| !v.is_empty())
        .unwrap_or_else(|| "/usr/local/share:/usr/share".into());
    dirs.extend(std::env::split_paths(&system_dirs));
    let current_desktop = std::env::var("XDG_CURRENT_DESKTOP").unwrap_or_default();
    let desktops: Vec<_> = current_desktop.split(':').filter(|v| !v.is_empty()).collect();
    let mut seen = HashSet::new();
    let mut result = Vec::new();
    for dir in dirs {
        let mut entries = Vec::new();
        scan(&dir.join("applications"), "", &mut entries)?;
        entries.sort_by(|a, b| a.0.cmp(&b.0));
        for (id, path) in entries {
            if !seen.insert(id) {
                continue;
            }
            let text = match std::fs::read_to_string(&path) {
                Ok(text) => text,
                Err(error) => {
                    eprintln!("kitvr-mascot: could not read {}: {error}", path.display());
                    continue;
                }
            };
            if let Some(name) = parse_entry(&text, &desktops) {
                result.push(Application { name, path });
            }
        }
    }
    result.sort_by(|a, b| a.name.to_lowercase().cmp(&b.name.to_lowercase()));
    Ok(result)
}

#[cfg(windows)]
fn scan_start_menu(dir: &std::path::Path, base: &std::path::Path, entries: &mut Vec<(String, Application)>) -> io::Result<()> {
    let children = match std::fs::read_dir(dir) {
        Ok(children) => children,
        Err(error) if error.kind() == io::ErrorKind::NotFound => return Ok(()),
        Err(error) => return Err(error),
    };
    for child in children {
        let child = child?;
        let kind = child.file_type()?;
        let path = child.path();
        if kind.is_dir() {
            scan_start_menu(&path, base, entries)?;
        } else if kind.is_file() && path.extension().and_then(|v| v.to_str())
            .is_some_and(|ext| ext.eq_ignore_ascii_case("lnk") || ext.eq_ignore_ascii_case("url")) {
            if let Some(name) = path.file_stem().and_then(|v| v.to_str()) {
                let id = path.strip_prefix(base).map_err(io::Error::other)?.to_string_lossy().to_lowercase();
                entries.push((id, Application { name: name.to_string(), path: path.clone() }));
            }
        }
    }
    Ok(())
}

#[cfg(windows)]
fn known_folder(id: &windows_sys::core::GUID) -> io::Result<PathBuf> {
    use std::os::windows::ffi::OsStringExt;
    use windows_sys::Win32::System::Com::CoTaskMemFree;
    use windows_sys::Win32::UI::Shell::SHGetKnownFolderPath;
    let mut path = std::ptr::null_mut();
    let result = unsafe { SHGetKnownFolderPath(id, 0, std::ptr::null_mut(), &mut path) };
    if result < 0 {
        return Err(io::Error::other(format!("Could not find Windows Start menu (HRESULT {result:#x})")));
    }
    let length = unsafe { (0..).find(|&i| *path.add(i) == 0).unwrap() };
    let value = std::ffi::OsString::from_wide(unsafe { std::slice::from_raw_parts(path, length) });
    unsafe { CoTaskMemFree(path.cast()) };
    Ok(PathBuf::from(value))
}

#[cfg(windows)]
pub fn list() -> io::Result<Vec<Application>> {
    use std::collections::HashSet;
    use windows_sys::Win32::UI::Shell::{FOLDERID_CommonPrograms, FOLDERID_Programs};
    let mut seen = HashSet::new();
    let mut result = Vec::new();
    for id in [&FOLDERID_Programs, &FOLDERID_CommonPrograms] {
        let dir = known_folder(id)?;
        let mut entries = Vec::new();
        scan_start_menu(&dir, &dir, &mut entries)?;
        entries.sort_by(|a, b| a.0.cmp(&b.0));
        for (id, app) in entries {
            if seen.insert(id) {
                result.push(app);
            }
        }
    }
    result.sort_by(|a, b| a.name.to_lowercase().cmp(&b.name.to_lowercase()));
    Ok(result)
}

#[cfg(not(any(target_os = "linux", windows)))]
pub fn list() -> io::Result<Vec<Application>> {
    Err(io::Error::new(io::ErrorKind::Unsupported, "Application menu is unavailable on this platform"))
}

#[cfg(target_os = "linux")]
pub fn launch(app: &Application) -> io::Result<()> {
    let output = std::process::Command::new("gio").arg("launch").arg(&app.path).output()?;
    if !output.status.success() {
        return Err(io::Error::other(format!(
            "Could not launch {}: {}", app.name, String::from_utf8_lossy(&output.stderr).trim()
        )));
    }
    Ok(())
}

#[cfg(windows)]
pub fn launch(app: &Application) -> io::Result<()> {
    use std::os::windows::ffi::OsStrExt;
    use windows_sys::Win32::System::Com::{CoInitializeEx, CoUninitialize, COINIT_APARTMENTTHREADED};
    use windows_sys::Win32::UI::Shell::ShellExecuteW;
    use windows_sys::Win32::UI::WindowsAndMessaging::SW_SHOWNORMAL;
    let path: Vec<u16> = app.path.as_os_str().encode_wide().chain(Some(0)).collect();
    let initialized = unsafe { CoInitializeEx(std::ptr::null(), COINIT_APARTMENTTHREADED as u32) };
    if initialized < 0 {
        return Err(io::Error::other(format!("Could not initialize Windows shell (HRESULT {initialized:#x})")));
    }
    let result = unsafe {
        ShellExecuteW(std::ptr::null_mut(), std::ptr::null(), path.as_ptr(),
            std::ptr::null(), std::ptr::null(), SW_SHOWNORMAL)
    } as isize;
    unsafe { CoUninitialize() };
    if result <= 32 {
        return Err(io::Error::other(format!("Could not launch {} (Windows shell error {result})", app.name)));
    }
    Ok(())
}

#[cfg(not(any(target_os = "linux", windows)))]
pub fn launch(_app: &Application) -> io::Result<()> {
    Err(io::Error::new(io::ErrorKind::Unsupported, "Application launch is unavailable on this platform"))
}

#[cfg(all(test, windows))]
mod windows_tests {
    use super::*;

    #[test]
    fn discovers_nested_start_menu_shortcuts() {
        let root = std::env::temp_dir().join(format!("kitvr-start-menu-{}", std::process::id()));
        std::fs::create_dir_all(root.join("Games")).unwrap();
        std::fs::write(root.join("Games").join("Example.LNK"), "").unwrap();
        std::fs::write(root.join("Games").join("ignore.txt"), "").unwrap();
        let mut apps = Vec::new();
        scan_start_menu(&root, &root, &mut apps).unwrap();
        assert_eq!(apps.len(), 1);
        assert_eq!(apps[0].1.name, "Example");
        std::fs::remove_file(root.join("Games").join("Example.LNK")).unwrap();
        std::fs::remove_file(root.join("Games").join("ignore.txt")).unwrap();
        std::fs::remove_dir(root.join("Games")).unwrap();
        std::fs::remove_dir(root).unwrap();
    }
}

#[cfg(all(test, target_os = "linux"))]
mod tests {
    use super::*;

    #[test]
    fn respects_desktop_entry_visibility() {
        assert_eq!(parse_entry("[Desktop Entry]\nType=Application\nName=Editor\n", &["GNOME"]),
                   Some("Editor".into()));
        assert!(parse_entry("[Desktop Entry]\nType=Application\nName=Hidden\nNoDisplay=true", &["GNOME"]).is_none());
        assert!(parse_entry("[Desktop Entry]\nType=Application\nName=Other\nOnlyShowIn=KDE;", &["GNOME"]).is_none());
        assert!(parse_entry("[Desktop Entry]\nType=Application\nName=Other\nNotShowIn=GNOME;", &["GNOME"]).is_none());
        assert!(parse_entry("[Other]\nType=Application\nName=Other", &["GNOME"]).is_none());
    }
}
