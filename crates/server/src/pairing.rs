use std::io::{self, Read, Write};
use std::net::{TcpListener, TcpStream};
use std::time::{Duration, Instant};

use kitvr_core::proto::crypto;
use ring::hmac;
use sha2::{Digest, Sha256};
use srp::{ClientG2048, ServerG2048};

const PORT: u16 = 9947;
const GROUP_BYTES: usize = 256;
const LIFETIME: Duration = Duration::from_secs(120);
const MAX_ATTEMPTS: usize = 5;
const IDENTITY: &[u8] = b"KitVR";
const CLIENT_LABEL: &[u8] = b"KitVR pairing client v1";
const KEY_LABEL: &[u8] = b"KitVR pairing key v1";
const DEVICE_LABEL: &[u8] = b"KitVR pairing device v1";
const DEVICE_ACK_LABEL: &[u8] = b"KitVR pairing device ack v1";

fn random<const N: usize>() -> io::Result<[u8; N]> {
    let mut bytes = [0; N];
    crypto::random_bytes(&mut bytes).map_err(io::Error::other)?;
    Ok(bytes)
}

fn code() -> io::Result<String> {
    loop {
        let value = u32::from_be_bytes(random()?);
        if value < 4_294_000_000 {
            return Ok(format!("{:06}", value % 1_000_000));
        }
    }
}

fn pad(value: &[u8]) -> io::Result<[u8; GROUP_BYTES]> {
    if value.len() > GROUP_BYTES {
        return Err(io::Error::new(io::ErrorKind::InvalidData, "invalid SRP value"));
    }
    let mut result = [0; GROUP_BYTES];
    result[GROUP_BYTES - value.len()..].copy_from_slice(value);
    Ok(result)
}

fn read_before(stream: &mut TcpStream, mut buffer: &mut [u8], deadline: Instant) -> io::Result<()> {
    while !buffer.is_empty() {
        let remaining = deadline.saturating_duration_since(Instant::now());
        if remaining.is_zero() {
            return Err(io::Error::new(io::ErrorKind::TimedOut, "pairing expired"));
        }
        stream.set_read_timeout(Some(remaining.min(Duration::from_secs(5))))?;
        let count = stream.read(buffer)?;
        if count == 0 {
            return Err(io::Error::new(io::ErrorKind::UnexpectedEof, "pairing connection closed"));
        }
        buffer = &mut buffer[count..];
    }
    Ok(())
}

fn authenticate(stream: &mut TcpStream, password: &str, deadline: Instant) -> io::Result<()> {
    let salt = random::<16>()?;
    let secret = random::<48>()?;
    let client = ClientG2048::<Sha256>::new();
    let server = ServerG2048::<Sha256>::new();
    let verifier = client.compute_verifier(IDENTITY, password.as_bytes(), &salt);
    let public = pad(&server.compute_public_ephemeral(&secret, &verifier))?;
    stream.write_all(b"KVP1")?;
    stream.write_all(&salt)?;
    stream.write_all(&public)?;

    let mut client_public = [0; GROUP_BYTES];
    let mut client_proof = [0; 32];
    read_before(stream, &mut client_public, deadline)?;
    read_before(stream, &mut client_proof, deadline)?;
    let state = server.process_reply(IDENTITY, &salt, &secret, &verifier, &client_public)
        .map_err(|_| io::Error::new(io::ErrorKind::PermissionDenied, "invalid pairing request"))?;
    let shared = Sha256::digest(state.key());
    let proof_key = hmac::Key::new(hmac::HMAC_SHA256, &shared);
    let transcript = [CLIENT_LABEL, &salt, &client_public, &public].concat();
    hmac::verify(&proof_key, &transcript, &client_proof)
        .map_err(|_| io::Error::new(io::ErrorKind::PermissionDenied, "pairing code rejected"))?;
    if Instant::now() >= deadline {
        return Err(io::Error::new(io::ErrorKind::TimedOut, "pairing expired"));
    }

    let pairing_key = random::<32>()?;
    let pending_uuid = format!("pending-{}", kitvr_core::paired_devices::encode_key(&random::<32>()?));
    let path = kitvr_core::paired_devices::devices_path(&kitvr_core::paired_devices::pairing_key_path()?);
    kitvr_core::paired_devices::record(&path, kitvr_core::paired_devices::PairedDevice {
        uuid: pending_uuid.clone(), name: "Unnamed headset".into(),
        credential: Some(kitvr_core::paired_devices::encode_key(&pairing_key)),
    })?;
    let encryption_key: [u8; 32] = hmac::sign(&proof_key, KEY_LABEL).as_ref().try_into().unwrap();
    let ciphertext = crypto::seal(&encryption_key, 0, &transcript, &pairing_key)
        .map_err(io::Error::other)?;
    stream.write_all(&ciphertext)?;
    if let Err(error) = stream.write_all(b"KVD1") {
        return match error.kind() {
            io::ErrorKind::BrokenPipe | io::ErrorKind::ConnectionReset => {
                let id = pending_uuid.replacen("pending-", "unnamed-", 1);
                kitvr_core::paired_devices::register_identity(&path, &pending_uuid, id, "Unnamed headset".into())
            }
            _ => Err(error),
        };
    }
    let mut length = [0; 2];
    if let Err(error) = read_before(stream, &mut length, deadline) {
        return match error.kind() {
            io::ErrorKind::UnexpectedEof | io::ErrorKind::ConnectionReset => {
                let id = pending_uuid.replacen("pending-", "unnamed-", 1);
                kitvr_core::paired_devices::register_identity(&path, &pending_uuid, id, "Unnamed headset".into())
            }
            _ => Err(error),
        };
    }
    let length = usize::from(u16::from_be_bytes(length));
    if !(53..=180).contains(&length) {
        return Err(io::Error::new(io::ErrorKind::InvalidData, "invalid device metadata length"));
    }
    let mut encrypted = vec![0; length];
    read_before(stream, &mut encrypted, deadline)?;
    let device_key: [u8; 32] = hmac::sign(&proof_key, DEVICE_LABEL).as_ref().try_into().unwrap();
    let device = crypto::open(&device_key, 0, &transcript, &encrypted)
        .map_err(|_| io::Error::new(io::ErrorKind::PermissionDenied, "invalid device metadata"))?;
    let (uuid, name) = device.split_at(36);
    let uuid = std::str::from_utf8(uuid).map_err(io::Error::other)?;
    let name = std::str::from_utf8(name).map_err(io::Error::other)?;
    if !uuid.bytes().enumerate().all(|(i, b)| {
        if [8, 13, 18, 23].contains(&i) { b == b'-' } else { b.is_ascii_hexdigit() && !b.is_ascii_uppercase() }
    }) || name.trim().is_empty() || name.chars().any(char::is_control) {
        return Err(io::Error::new(io::ErrorKind::InvalidData, "invalid device identity"));
    }
    if Instant::now() >= deadline {
        return Err(io::Error::new(io::ErrorKind::TimedOut, "pairing expired"));
    }
    kitvr_core::paired_devices::register_identity(&path, &pending_uuid, uuid.to_string(), name.to_string())?;
    stream.write_all(hmac::sign(&proof_key, &[DEVICE_ACK_LABEL, encrypted.as_slice()].concat()).as_ref())?;
    Ok(())
}

pub fn serve() -> io::Result<()> {
    let listener = TcpListener::bind(("0.0.0.0", PORT))?;
    let password = code()?;
    println!("pairing code: {password}");
    io::stdout().flush()?;
    serve_listener(listener, &password, LIFETIME, MAX_ATTEMPTS)
}

fn serve_listener(listener: TcpListener, password: &str,
                  lifetime: Duration, max_attempts: usize) -> io::Result<()> {
    listener.set_nonblocking(true)?;
    let deadline = Instant::now() + lifetime;
    let mut attempts = 0;
    while Instant::now() < deadline && attempts < max_attempts {
        match listener.accept() {
            Ok((mut stream, _)) => {
                attempts += 1;
                let remaining = deadline.saturating_duration_since(Instant::now());
                let timeout = remaining.min(Duration::from_secs(5));
                if timeout.is_zero() { break; }
                stream.set_read_timeout(Some(timeout))?;
                stream.set_write_timeout(Some(timeout))?;
                match authenticate(&mut stream, password, deadline) {
                    Ok(()) => {
                        println!("pairing complete");
                        return Ok(());
                    }
                    Err(error) => eprintln!("pairing attempt failed: {error}"),
                }
            }
            Err(error) if error.kind() == io::ErrorKind::WouldBlock => std::thread::sleep(Duration::from_millis(50)),
            Err(error) => return Err(error),
        }
    }
    Err(io::Error::new(io::ErrorKind::TimedOut, "pairing expired or attempt limit reached"))
}

#[cfg(test)]
mod tests {
    use super::*;

    fn connection() -> (TcpStream, std::thread::JoinHandle<io::Result<()>>) {
        let listener = TcpListener::bind(("127.0.0.1", 0)).unwrap();
        let client = TcpStream::connect(listener.local_addr().unwrap()).unwrap();
        let handle = std::thread::spawn(move || {
            let (mut stream, _) = listener.accept()?;
            authenticate(&mut stream, "123456", Instant::now() + Duration::from_secs(2))
        });
        (client, handle)
    }

    #[test]
    fn rejects_invalid_public_value_without_releasing_key() {
        let (mut stream, worker) = connection();
        let mut challenge = [0; 4 + 16 + GROUP_BYTES];
        stream.read_exact(&mut challenge).unwrap();
        stream.write_all(&[0; GROUP_BYTES + 32]).unwrap();
        let mut reply = [0; 48];
        assert!(stream.read_exact(&mut reply).is_err());
        assert_eq!(worker.join().unwrap().unwrap_err().kind(), io::ErrorKind::PermissionDenied);
    }

    #[test]
    fn rejects_expired_request() {
        let listener = TcpListener::bind(("127.0.0.1", 0)).unwrap();
        let _client = TcpStream::connect(listener.local_addr().unwrap()).unwrap();
        let (mut server, _) = listener.accept().unwrap();
        let result = authenticate(&mut server, "123456", Instant::now());
        assert_eq!(result.unwrap_err().kind(), io::ErrorKind::TimedOut);
    }

    #[test]
    fn limits_attempts_and_expires_without_a_client() {
        let listener = TcpListener::bind(("127.0.0.1", 0)).unwrap();
        let address = listener.local_addr().unwrap();
        let worker = std::thread::spawn(move || {
            serve_listener(listener, "123456", Duration::from_secs(3), 2)
        });
        for _ in 0..2 {
            let mut stream = TcpStream::connect(address).unwrap();
            let mut challenge = [0; 4 + 16 + GROUP_BYTES];
            stream.read_exact(&mut challenge).unwrap();
            stream.write_all(&[0; GROUP_BYTES + 32]).unwrap();
        }
        assert_eq!(worker.join().unwrap().unwrap_err().kind(), io::ErrorKind::TimedOut);
        assert!(TcpStream::connect(address).is_err());
        let listener = TcpListener::bind(("127.0.0.1", 0)).unwrap();
        let start = Instant::now();
        let result = serve_listener(listener, "123456", Duration::from_millis(100), 5);
        assert_eq!(result.unwrap_err().kind(), io::ErrorKind::TimedOut);
        assert!(start.elapsed() < Duration::from_secs(1));
    }
}
