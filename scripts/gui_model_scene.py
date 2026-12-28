"""Build a short, silent VMD exercise for local MMD models."""

import math
from pathlib import Path
import shutil
import struct

from freeze_scene_compare import sha256


def model_name(data):
    if data.startswith(b"Pmd"):
        return data[7:27].partition(b"\0")[0]
    if data.startswith(b"PMX ") and data[8:10] == b"\x08\x00":
        length, = struct.unpack_from("<I", data, 17)
        if length > len(data) - 21:
            raise ValueError("truncated PMX model name")
        return data[21:21 + length].decode("utf-16-le").encode("cp932", "replace")
    raise ValueError("expected PMD or MMD 9.32-compatible UTF-16 PMX")


def model_motion(name, offset, still, last):
    # Move the foot IK targets with the center. Rotate the torso, head and arm
    # independently so both rigid and blended skinning are exercised.
    shifts = ("センター", "左足ＩＫ", "右足ＩＫ")
    rotations = (("上半身", 1, 24), ("頭", 0, -15), ("左腕", 2, 34))
    curve = bytes([20] * 8 + [107] * 8)
    interpolation = b"".join(curve[i:].ljust(16, b"\0") for i in range(4))
    bones = []
    for frame in (0, last):
        for bone in shifts:
            bones.append(struct.pack("<15sI7f64s", bone.encode("cp932"), frame,
                                     offset, 0, 0, 0, 0, 0, 1, interpolation))
        for bone, axis, degrees in rotations:
            xyz = [0, 0, 0]
            half_angle = math.radians(degrees if frame else 0) / 2
            xyz[axis] = math.sin(half_angle)
            bones.append(struct.pack("<15sI7f64s", bone.encode("cp932"), frame,
                                     0, 0, 0, *xyz, math.cos(half_angle), interpolation))
    header = struct.pack("<30s20sI", b"Vocaloid Motion Data 0002", name, len(bones))
    morphs = [struct.pack("<15sIf", "まばたき".encode("cp932"), frame, weight)
              for frame, weight in ((0, 0), (still, 1), (last, 0))]
    # Empty camera, light, self-shadow and display tracks.
    return header + b"".join(bones) + struct.pack("<I", len(morphs)) + b"".join(morphs) + bytes(16)


def prepare_models(paths, root, still, last):
    models = []
    for index, path in enumerate(paths):
        path = path.resolve(strict=True)
        if path.suffix.lower() not in (".pmd", ".pmx"):
            raise ValueError(f"expected a .pmd or .pmx file: {path}")
        data = path.read_bytes()
        name = model_name(data)
        if not name or len(name) > 20:
            raise ValueError(f"{path}: VMD target name must fit the 20-byte field")
        if len(str(path).encode("cp932")) >= 256:
            raise ValueError(f"{path}: path too long for a PMM model reference")
        motion = root / f"pose-{index}.vmd"
        offset = 0 if len(paths) == 1 else (4.7 if index == 0 else -4.7)
        motion.write_bytes(model_motion(name, offset, still, last))
        models.append((path, motion))
    return models


def describe_models(models):
    return [dict(path=str(path), sha256=sha256(path.read_bytes()),
                 motion=motion.name, motion_sha256=sha256(motion.read_bytes()))
            for path, motion in models]


def check_models(scene, models):
    if len(scene["models"]) != len(models):
        return False
    for entry, (path, _) in zip(scene["models"], models):
        if (Path(entry["path"]) != path or not entry["load_complete"]
                or entry["bone_keys"]["additional_records"] != 6
                or entry["morph_keys"]["additional_records"] != 2
                or not entry["toon_enabled"] or entry["edge_scale"] <= 0):
            return False
    return True


def pmx_textures(data):
    """Locate the texture table without loading the skeleton or simulation."""
    model_name(data)
    if not data.startswith(b"PMX "):
        raise ValueError("texture reload requires a PMX")
    extra_uv, vertex_size, _, _, bone_size = data[10:15]
    # BDEF1, BDEF2, BDEF4, SDEF, QDEF. Each vertex ends with its edge scale.
    weights = (bone_size, 2 * bone_size + 4, 4 * bone_size + 16,
               2 * bone_size + 40, 4 * bone_size + 16)
    offset = 17

    def count():
        nonlocal offset
        value, = struct.unpack_from("<I", data, offset)
        offset += 4
        return value

    for _ in range(4):
        length = count()
        offset += length
    for _ in range(count()):
        offset += 32 + 16 * extra_uv
        if offset >= len(data) or data[offset] >= len(weights):
            raise ValueError("invalid PMX vertex")
        offset += 1 + weights[data[offset]] + 4
    indices = count()
    offset += vertex_size * indices
    for _ in range(count()):
        size = count()
        if offset + size > len(data):
            raise ValueError("truncated PMX texture name")
        name = data[offset:offset + size].decode("utf-16-le")
        offset += size
        if name:
            yield Path(name)


def reload_project(shared, models, relative, directory):
    """Redirect one PMX reference in a private PMM to a disposable texture set."""
    pmx, = [path for path, _ in models if path.suffix.lower() == ".pmx"]
    directory.mkdir()
    local = directory / "model.pmx"
    shutil.copyfile(pmx, local)
    textures = set(pmx_textures(local.read_bytes()))
    if relative not in textures:
        raise ValueError(f"{relative} is not in the PMX texture table")
    for name in textures:
        if name.anchor or ".." in name.parts or ":" in str(name):
            raise ValueError(f"reload requires model-local textures: {name}")
        source = (pmx.parent / name).resolve(strict=True)
        if not source.is_relative_to(pmx.parent):
            raise ValueError(f"texture outside model folder: {source}")
        target = directory / name
        target.parent.mkdir(parents=True, exist_ok=True)
        shutil.copyfile(source, target)

    project = shared.read_bytes()
    old = str(pmx).encode("cp932") + b"\0"
    new = str(local).encode("cp932") + b"\0"
    if project.count(old) != 1 or len(new) > 256:
        raise ValueError("expected a single absolute PMX path in the shared PMM")
    offset = project.index(old)
    result = directory / "reload.pmm"
    result.write_bytes(project[:offset] + new.ljust(256, b"\0") + project[offset + 256:])
    return result, directory / relative
