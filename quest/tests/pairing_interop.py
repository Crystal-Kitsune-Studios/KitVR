"""Exercise the Quest Java pairing client against the Rust pairing service."""

import os
import json
from pathlib import Path
import subprocess
import sys
import tempfile

root = Path(__file__).resolve().parents[2]
jar = Path(sys.argv[1]).resolve()
key = "0123456789abcdef" * 4
with tempfile.TemporaryDirectory() as directory:
    directory = Path(directory)
    key_path = directory / "pairing.key"
    key_path.write_text(key + "\n")
    key_path.chmod(0o600)
    subprocess.run([
        "javac", "-cp", str(jar), "-d", str(directory),
        str(root / "quest/app/src/main/java/com/crystalkitsune/kitvr/PairingClient.java"),
        str(root / "quest/tests/PairingInterop.java"),
    ], check=True)
    env = dict(os.environ, KITVR_PAIRING_KEY_FILE=str(key_path))
    server = subprocess.Popen(
        [str(root / "target/debug/kitvr-server"), "--pair"],
        stdout=subprocess.PIPE, stderr=subprocess.PIPE, text=True, env=env,
    )
    try:
        line = server.stdout.readline().strip()
        if not line.startswith("pairing code: "):
            raise RuntimeError(f"Pairing server did not print a code: {line!r}")
        code = line.split(": ", 1)[1]
        wrong_code = "000000" if code != "000000" else "000001"
        command = ["java", "-cp", f"{directory}{os.pathsep}{jar}",
                   "com.crystalkitsune.kitvr.PairingInterop"]
        wrong = subprocess.run(command + [wrong_code, key], capture_output=True, timeout=20)
        if wrong.returncode == 0:
            raise AssertionError("Incorrect pairing code was accepted")
        correct = subprocess.run(command + [code, key], capture_output=True, text=True, timeout=20)
        if correct.returncode != 0:
            raise AssertionError(f"Valid pairing failed: {correct.stderr}")
        if server.wait(timeout=10) != 0:
            raise AssertionError(f"Pairing server failed: {server.stderr.read()}")
        devices = json.loads((directory / "pairing.key.devices.json").read_text())
        assert len(devices) == 1
        assert devices[0]["uuid"] == "0ee47b12-3bac-44e1-bc97-5fb7a9477153"
        assert devices[0]["name"] == "Quest test"
        assert devices[0]["credential"] == correct.stdout.strip()
        assert devices[0]["credential"] != key
        print("Incorrect code rejected; Java client paired successfully with the Rust server.")
    finally:
        if server.poll() is None:
            server.terminate()
            server.wait()
