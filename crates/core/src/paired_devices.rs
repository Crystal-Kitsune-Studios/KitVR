use std::io;
use std::io::Write;
use std::path::{Path, PathBuf};

use fs2::FileExt;

#[derive(Clone, PartialEq, Eq, serde::Deserialize, serde::Serialize)]
pub struct PairedDevice {
    pub uuid: String,
    pub name: String,
    #[serde(default, skip_serializing_if = "Option::is_none")]
    pub credential: Option<String>,
}

impl std::fmt::Debug for PairedDevice {
    fn fmt(&self, f: &mut std::fmt::Formatter<'_>) -> std::fmt::Result {
        f.debug_struct("PairedDevice").field("uuid", &self.uuid).field("name", &self.name)
            .field("credential", &self.credential.as_ref().map(|_| "[redacted]")).finish()
    }
}

pub fn pairing_key_path() -> io::Result<PathBuf> {
    if let Some(path) = std::env::var_os("KITVR_PAIRING_KEY_FILE") {
        return Ok(PathBuf::from(path));
    }
    #[cfg(windows)]
    let root = std::env::var_os("APPDATA")
        .map(PathBuf::from)
        .or_else(|| std::env::var_os("USERPROFILE").map(|home| PathBuf::from(home).join("AppData").join("Roaming")))
        .ok_or_else(|| io::Error::other("APPDATA or USERPROFILE is required for pairing key storage"))?;
    #[cfg(not(windows))]
    let root = std::env::var_os("XDG_CONFIG_HOME")
        .map(PathBuf::from)
        .or_else(|| std::env::var_os("HOME").map(|home| PathBuf::from(home).join(".config")))
        .ok_or_else(|| io::Error::other("XDG_CONFIG_HOME or HOME is required for pairing key storage"))?;
    Ok(root.join("kitvr").join("pairing.key"))
}

pub fn devices_path(key_path: &Path) -> PathBuf {
    let mut path = key_path.as_os_str().to_os_string();
    path.push(".devices.json");
    PathBuf::from(path)
}

fn read_devices(path: &Path) -> io::Result<Vec<PairedDevice>> {
    match read_private(path) {
        Ok(data) => serde_json::from_slice(&data).map_err(io::Error::other),
        Err(error) if error.kind() == io::ErrorKind::NotFound => Ok(Vec::new()),
        Err(error) => Err(error),
    }
}

fn read_private(path: &Path) -> io::Result<Vec<u8>> {
    let file = std::fs::File::open(path)?;
    #[cfg(unix)]
    {
        use std::os::unix::fs::PermissionsExt;
        if file.metadata()?.permissions().mode() & 0o077 != 0 {
            return Err(io::Error::new(io::ErrorKind::PermissionDenied,
                format!("{} must be accessible only to its owner", path.display())));
        }
    }
    use std::io::Read;
    let mut data = Vec::new();
    file.take(1024 * 1024 + 1).read_to_end(&mut data)?;
    if data.len() > 1024 * 1024 {
        return Err(io::Error::new(io::ErrorKind::InvalidData, "pairing file is too large"));
    }
    Ok(data)
}

fn lock(path: &Path) -> io::Result<std::fs::File> {
    if let Some(parent) = path.parent().filter(|p| !p.as_os_str().is_empty()) {
        std::fs::create_dir_all(parent)?;
    }
    let mut name = path.as_os_str().to_os_string();
    name.push(".lock");
    let mut options = std::fs::OpenOptions::new();
    options.read(true).write(true).create(true);
    #[cfg(unix)]
    {
        use std::os::unix::fs::OpenOptionsExt;
        options.mode(0o600);
    }
    let file = options.open(PathBuf::from(name))?;
    file.lock_exclusive()?;
    Ok(file)
}

pub fn load(path: &Path) -> io::Result<Vec<PairedDevice>> {
    let _lock = lock(path)?;
    read_devices(path)
}

fn write_atomic(path: &Path, data: &[u8]) -> io::Result<()> {
    let mut temp = path.as_os_str().to_os_string();
    temp.push(format!(".{}.tmp", std::process::id()));
    let temp = PathBuf::from(temp);
    let mut options = std::fs::OpenOptions::new();
    options.write(true).create_new(true);
    #[cfg(unix)]
    {
        use std::os::unix::fs::OpenOptionsExt;
        options.mode(0o600);
    }
    let mut file = options.open(&temp)?;
    let result = file.write_all(data).and_then(|()| {
        file.sync_all()?;
        drop(file);
        std::fs::rename(&temp, path)
    });
    if result.is_err() {
        let _ = std::fs::remove_file(temp);
    }
    result
}

fn write_devices(path: &Path, devices: &[PairedDevice]) -> io::Result<()> {
    let data = serde_json::to_vec_pretty(devices).map_err(io::Error::other)?;
    write_atomic(path, &data)
}

pub fn record(path: &Path, device: PairedDevice) -> io::Result<()> {
    let _lock = lock(path)?;
    let mut devices = read_devices(path)?;
    if let Some(existing) = devices.iter_mut().find(|item| item.uuid == device.uuid) {
        *existing = device;
    } else {
        devices.push(device);
    }
    write_devices(path, &devices)
}

pub fn register_identity(path: &Path, pending_uuid: &str, uuid: String, name: String) -> io::Result<()> {
    let _lock = lock(path)?;
    let mut devices = read_devices(path)?;
    let index = devices.iter().position(|d| d.uuid == pending_uuid)
        .ok_or_else(|| io::Error::new(io::ErrorKind::NotFound, "pairing credential was revoked"))?;
    let credential = devices.remove(index).credential;
    devices.retain(|d| d.uuid != uuid);
    devices.push(PairedDevice { uuid, name, credential });
    write_devices(path, &devices)
}

pub fn encode_key(key: &[u8; 32]) -> String {
    key.iter().map(|byte| format!("{byte:02x}")).collect()
}

pub fn decode_key(hex: &str) -> io::Result<[u8; 32]> {
    let hex = hex.trim();
    if hex.len() != 64 || !hex.bytes().all(|b| b.is_ascii_hexdigit()) {
        return Err(io::Error::new(io::ErrorKind::InvalidData, "invalid pairing credential"));
    }
    let mut key = [0; 32];
    for (i, pair) in hex.as_bytes().chunks_exact(2).enumerate() {
        let digit = |b: u8| (b as char).to_digit(16).unwrap() as u8;
        key[i] = digit(pair[0]) << 4 | digit(pair[1]);
    }
    Ok(key)
}

// Reads both files under the same lock used by pairing and revocation.
pub fn credentials(key_path: &Path) -> io::Result<([u8; 32], Vec<[u8; 32]>)> {
    let path = devices_path(key_path);
    let _lock = lock(&path)?;
    let bytes = read_private(key_path)?;
    let legacy = decode_key(std::str::from_utf8(&bytes).map_err(io::Error::other)?)?;
    let devices = read_devices(&path)?.into_iter().filter_map(|d| d.credential)
        .map(|key| decode_key(&key)).collect::<io::Result<Vec<_>>>()?;
    Ok((legacy, devices))
}

pub fn revoke(key_path: &Path, uuid: Option<&str>) -> io::Result<()> {
    let path = devices_path(key_path);
    let _lock = lock(&path)?;
    let mut devices = read_devices(&path)?;
    if let Some(uuid) = uuid {
        if !devices.iter().any(|d| d.uuid == uuid) {
            return Err(io::Error::new(io::ErrorKind::NotFound, "device no longer exists"));
        }
    }
    let mut new_key = [0; 32];
    kitvr_proto::crypto::random_bytes(&mut new_key).map_err(io::Error::other)?;
    // Rotate first: an interrupted operation must never leave the old shared key usable.
    write_atomic(key_path, format!("{}\n", encode_key(&new_key)).as_bytes())?;
    devices.retain(|d| d.credential.is_some()
        && !d.uuid.starts_with("pending-")
        && Some(d.uuid.as_str()) != uuid);
    write_devices(&path, &devices)
}

#[cfg(test)]
mod tests {
    use super::*;

    #[test]
    fn records_and_updates_devices() {
        let root = std::env::temp_dir().join(format!("kitvr-devices-{}", std::process::id()));
        std::fs::create_dir_all(&root).unwrap();
        let path = root.join("devices.json");
        let device = PairedDevice { uuid: "id-1".into(), name: "Quest".into(), credential: None };
        record(&path, device.clone()).unwrap();
        assert_eq!(load(&path).unwrap(), vec![device]);
        let renamed = PairedDevice { uuid: "id-1".into(), name: "Quest 2".into(), credential: None };
        record(&path, renamed.clone()).unwrap();
        assert_eq!(load(&path).unwrap(), vec![renamed]);
        std::fs::remove_file(path).unwrap();
        std::fs::remove_file(root.join("devices.json.lock")).unwrap();
        std::fs::remove_dir(root).unwrap();
    }

    #[test]
    fn revocation_rotates_shared_key_and_keeps_other_device_credentials() {
        let root = std::env::temp_dir().join(format!("kitvr-revoke-{}", std::process::id()));
        std::fs::create_dir_all(&root).unwrap();
        let key_path = root.join("pairing.key");
        std::fs::write(&key_path, encode_key(&[1; 32])).unwrap();
        #[cfg(unix)]
        {
            use std::os::unix::fs::PermissionsExt;
            std::fs::set_permissions(&key_path, std::fs::Permissions::from_mode(0o600)).unwrap();
        }
        let path = devices_path(&key_path);
        for (uuid, credential) in [("legacy", None), ("one", Some(encode_key(&[2; 32]))), ("two", Some(encode_key(&[3; 32]))), ("pending-test", Some(encode_key(&[4; 32])))] {
            record(&path, PairedDevice { uuid: uuid.into(), name: uuid.into(), credential }).unwrap();
        }
        revoke(&key_path, Some("one")).unwrap();
        let (legacy, keys) = credentials(&key_path).unwrap();
        assert_ne!(legacy, [1; 32]);
        assert_eq!(keys, vec![[3; 32]]);
        assert_eq!(load(&path).unwrap()[0].uuid, "two");
        assert!(register_identity(&path, "pending-test", "one".into(), "Quest".into()).is_err());
        assert!(revoke(&key_path, Some("one")).is_err());
        std::fs::remove_file(key_path).unwrap();
        std::fs::remove_file(&path).unwrap();
        let mut lock_path = path.as_os_str().to_os_string();
        lock_path.push(".lock");
        std::fs::remove_file(PathBuf::from(lock_path)).unwrap();
        std::fs::remove_dir(root).unwrap();
    }
}
