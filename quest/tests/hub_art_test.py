import hashlib
import importlib.util
import json
import struct
import tempfile
import unittest
from pathlib import Path

tool = Path(__file__).resolve().parents[1] / "tools" / "build_hub_art.py"
spec = importlib.util.spec_from_file_location("build_hub_art", tool)
hub_art = importlib.util.module_from_spec(spec)
spec.loader.exec_module(hub_art)


class HubArtTest(unittest.TestCase):
    def test_quantized_mesh_and_parent_transform(self):
        positions = struct.pack("<9h", 0, 0, 0, 32767, 0, 0, 0, 32767, 0)
        indices = struct.pack("<3H", 0, 1, 2)
        binary = positions + indices
        model = {
            "asset": {"version": "2.0"},
            "scenes": [{"nodes": [0]}],
            "nodes": [{"translation": [1, 2, 3], "children": [1]},
                      {"scale": [2, 2, 2], "mesh": 0}],
            "meshes": [{"primitives": [{"attributes": {"POSITION": 0}, "indices": 1, "material": 0}]}],
            "materials": [{"pbrMetallicRoughness": {"baseColorFactor": [1, 0, 0, 1]}}],
            "accessors": [{"type": "VEC3", "componentType": 5122, "count": 3, "bufferView": 0},
                          {"type": "SCALAR", "componentType": 5123, "count": 3, "bufferView": 1}],
            "bufferViews": [{"byteOffset": 0, "byteLength": len(positions)},
                            {"byteOffset": len(positions), "byteLength": len(indices)}],
        }
        payload = json.dumps(model).encode()
        payload += b" " * (-len(payload) % 4)
        data = (struct.pack("<4sIIII", b"glTF", 2, 28 + len(payload) + len(binary),
                            len(payload), 0x4E4F534A) + payload +
                struct.pack("<II", len(binary), 0x004E4942) + binary)
        with tempfile.TemporaryDirectory() as directory:
            path = Path(directory) / "model.glb"
            path.write_bytes(data)
            vertices = hub_art.load_model(path, hashlib.sha256(data).hexdigest())
            self.assertEqual([v[0] for v in vertices], [(1, 2, 3), (3, 2, 3), (1, 4, 3)])
            self.assertGreater(vertices[0][1][0], 0)
            self.assertEqual(vertices[0][1][1:], (0, 0))
            with self.assertRaisesRegex(ValueError, "SHA-256"):
                hub_art.load_model(path, "wrong")


if __name__ == "__main__":
    unittest.main()
