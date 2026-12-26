"""Shared CTest launcher discovery and file comparisons for native reference checks."""

import json
from pathlib import Path
import subprocess


def native_command(build, config, arch, test="motion_file_native"):
    query = ["ctest", "--test-dir", str(build), "-C", config, "-R", f"^{test}$",
             "--show-only=json-v1"]
    tests = json.loads(subprocess.check_output(query))["tests"]
    if len(tests) != 1 or "command" not in tests[0]:
        raise RuntimeError(f"{build} needs {test} and its original MMD executable")
    # CTest supplies the fixed-address launcher for the 32-bit reference.
    command = tests[0]["command"]
    if test == "project_roundtrip_native":
        if Path(command[1]).name != "compare_project_saves.py":
            raise RuntimeError("unexpected project comparison command")
        command = command[2:]
    runner = next(Path(arg) for arg in command[:command.index("--original")]
                  if Path(arg).stem.endswith(("_reference_test", "scene_roundtrip_test")))
    with runner.open("rb") as image:
        image.seek(0x3C)
        image.seek(int.from_bytes(image.read(4), "little"))
        if image.read(4) != b"PE\0\0" or image.read(2) != {"x64": b"\x64\x86", "x86": b"\x4c\x01"}[arch]:
            raise RuntimeError(f"{runner} is not the expected {arch} executable")
    return command


def compare(left, right):
    data = left.read_bytes()
    other = right.read_bytes()
    if not data:
        raise RuntimeError(f"{left.name} is empty")
    if data != other:
        offset = next((i for i, (a, b) in enumerate(zip(data, other)) if a != b),
                      min(len(data), len(other)))
        raise RuntimeError(f"{left.name} differs at byte {offset} ({len(data)} vs {len(other)} bytes)")
    print(f"{left.name} matches ({len(data)} bytes)", flush=True)
