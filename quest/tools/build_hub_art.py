#!/usr/bin/env python3
"""Convert the documented, separately downloaded CC0 Hub models to a static mesh."""

import argparse
import hashlib
import json
import math
import struct
from pathlib import Path

MODELS = {
    "desk": ("c364f4e86dfbb57981f8b1e4618e36f1c51205761f929ae7a5b36ef61d637d01", [(1.8, -1.05, -3.1, 0)]),
    "sofa": ("b637387efff1668c9c445f0b3f3be3610fecd6ed367b8a8f363f49bc508594f5", [(-2.70, -1.5, -0.5, math.pi), (-1.60, -1.5, -0.5, math.pi)]),
    "table": ("7b42d2ef492a4a22019284e42c37564fb60ae38868d32ac784980b4874ed53a7", [(0, -1.5, -1.2, 0)]),
    "chair": ("096ec2b488d637c06341d1a42f32030c7a48b5dff97edff68f916db931fc7674", [(2.1, -1.05, -2.45, math.pi)]),
    "rack": ("a2ab7fca7d754c654d3a9229663b0392462830c7d7f679ca0728aebc42f32218", [(3.30, -1.05, -3.35, 0)]),
    "door": ("ceea83a202e26a93401865f9ebecddcd328c59c5c96cbddf59d272131c4e8a40", [(-1.75, -1.5, 3.78, math.pi)]),
    "holo": ("3f92630172e7c973b7576e5bfe6e327dd4fd61d33b2e30a3aec3b0dc1e75217e", [(0.65, -1.05, -3.1, 0)]),
}


def rotate(q, v):
    x, y, z, w = q
    a, b, c = v
    tx, ty, tz = 2 * (y * c - z * b), 2 * (z * a - x * c), 2 * (x * b - y * a)
    return (a + w * tx + y * tz - z * ty, b + w * ty + z * tx - x * tz,
            c + w * tz + x * ty - y * tx)


def transform(point, chain):
    for node in reversed(chain):
        scale = node.get("scale", [1, 1, 1])
        point = rotate(node.get("rotation", [0, 0, 0, 1]), tuple(point[i] * scale[i] for i in range(3)))
        translation = node.get("translation", [0, 0, 0])
        point = tuple(point[i] + translation[i] for i in range(3))
    return point


def load_model(path, expected_hash):
    data = path.read_bytes()
    if hashlib.sha256(data).hexdigest() != expected_hash:
        raise ValueError(f"{path}: unexpected SHA-256")
    magic, version, size, json_size, json_type = struct.unpack_from("<4sIIII", data)
    if magic != b"glTF" or version != 2 or size != len(data) or json_type != 0x4E4F534A:
        raise ValueError(f"{path}: invalid GLB header")
    model = json.loads(data[20:20 + json_size])
    binary_size, binary_type = struct.unpack_from("<II", data, 20 + json_size)
    if binary_type != 0x004E4942 or 28 + json_size + binary_size != len(data):
        raise ValueError(f"{path}: invalid GLB binary chunk")
    binary = memoryview(data)[28 + json_size:]

    def accessor(index, expected_type, component, fmt):
        item = model["accessors"][index]
        if item["type"] != expected_type or item["componentType"] != component or "sparse" in item:
            raise ValueError(f"{path}: unsupported accessor")
        view = model["bufferViews"][item["bufferView"]]
        if view.get("buffer", 0) != 0:
            raise ValueError(f"{path}: unsupported buffer")
        start = view.get("byteOffset", 0) + item.get("byteOffset", 0)
        stride = view.get("byteStride", struct.calcsize(fmt))
        end = start + (item["count"] - 1) * stride + struct.calcsize(fmt)
        if start < 0 or end > view.get("byteOffset", 0) + view["byteLength"] or end > len(binary):
            raise ValueError(f"{path}: accessor out of bounds")
        return [struct.unpack_from(fmt, binary, start + i * stride) for i in range(item["count"])]

    vertices = []

    def visit(index, chain):
        node = model["nodes"][index]
        if "matrix" in node:
            raise ValueError(f"{path}: matrix nodes are unsupported")
        chain = chain + [node]
        if "mesh" in node:
            for primitive in model["meshes"][node["mesh"]]["primitives"]:
                if primitive.get("mode", 4) != 4:
                    raise ValueError(f"{path}: non-triangle mesh")
                positions = accessor(primitive["attributes"]["POSITION"], "VEC3", 5122, "<hhh")
                positions = [transform(tuple(max(-1, v / 32767) for v in p), chain) for p in positions]
                indices = accessor(primitive["indices"], "SCALAR", 5123, "<H")
                if len(indices) % 3:
                    raise ValueError(f"{path}: incomplete triangle")
                material = model["materials"][primitive["material"]]
                color = material.get("pbrMetallicRoughness", {}).get("baseColorFactor", [1, 1, 1, 1])[:3]
                emissive = material.get("emissiveFactor", [0, 0, 0])
                color = tuple(min(1.0, max(0.0, color[i] + emissive[i] * 0.3)) for i in range(3))
                for i in range(0, len(indices), 3):
                    triangle = [positions[indices[i + j][0]] for j in range(3)]
                    a, b, c = triangle
                    u = tuple(b[j] - a[j] for j in range(3))
                    v = tuple(c[j] - a[j] for j in range(3))
                    normal = (u[1] * v[2] - u[2] * v[1], u[2] * v[0] - u[0] * v[2],
                              u[0] * v[1] - u[1] * v[0])
                    length = math.sqrt(sum(n * n for n in normal))
                    light = 0.65 if length == 0 else 0.65 + 0.35 * max(0, (normal[0] * -0.3 + normal[1] * 0.85 + normal[2] * 0.43) / length)
                    shaded = tuple(min(1.0, component * light + emissive[j] * 0.12) for j, component in enumerate(color))
                    vertices.extend((point, shaded) for point in triangle)
        for child in node.get("children", []):
            visit(child, chain)

    for root in model["scenes"][model.get("scene", 0)]["nodes"]:
        visit(root, [])
    return vertices


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("models", type=Path, help="directory containing the documented GLB models")
    parser.add_argument("output", type=Path, help="output mesh, outside the repository")
    args = parser.parse_args()
    result = bytearray()
    count = 0
    for name, (digest, placements) in MODELS.items():
        mesh = load_model(args.models / (name + ".glb"), digest)
        for x, y, z, yaw in placements:
            c, s = math.cos(yaw), math.sin(yaw)
            for (px, py, pz), color in mesh:
                vertex = (c * px + s * pz + x, py + y, -s * px + c * pz + z, *color)
                if not all(math.isfinite(value) for value in vertex):
                    raise ValueError(f"{name}: non-finite vertex")
                result.extend(struct.pack("<6f", *vertex))
                count += 1
    if count > 200000:
        raise ValueError("mesh exceeds the Quest vertex budget")
    args.output.write_bytes(struct.pack("<4sI", b"KVM2", count) + result)
    print(f"Wrote {count // 3} triangles to {args.output}")


if __name__ == "__main__":
    main()
