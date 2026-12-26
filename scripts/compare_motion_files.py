"""Compare motion exports across architectures, then load each set in the other build."""

import argparse
import json
from pathlib import Path
import subprocess
import tempfile


def native_command(build, config, arch):
    query = ["ctest", "--test-dir", str(build), "-C", config, "-R", "^motion_file_native$",
             "--show-only=json-v1"]
    tests = json.loads(subprocess.check_output(query))["tests"]
    if len(tests) != 1 or "command" not in tests[0]:
        raise RuntimeError(f"{build} needs motion_file_native and its original MMD executable")
    # CTest supplies the fixed-address launcher for the 32-bit reference.
    command = tests[0]["command"]
    runner = Path(command[command.index("--original") - 1])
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


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--x64", type=Path, required=True, help="x64 CMake build tree")
    parser.add_argument("--x86", type=Path, required=True, help="x86 CMake build tree")
    parser.add_argument("--config", default="Release")
    args = parser.parse_args()
    builds = {"x64": args.x64.resolve(), "x86": args.x86.resolve()}
    commands = {arch: native_command(build, args.config, arch) for arch, build in builds.items()}

    with tempfile.TemporaryDirectory(prefix="mds-motion-") as tmp:
        root = Path(tmp)
        for arch, command in commands.items():
            subprocess.run([*command, "--export", root / arch], cwd=builds[arch],
                           timeout=90, check=True)

        files = ["model.vmd", "camera.vmd", "port.vpd", "enhanced.pmd",
                 "480.txt", "544.txt", "672.txt", "960.txt", "1024.txt", "1536.txt"]
        for name in files:
            compare(root / "x64" / "assets" / name, root / "x86" / "assets" / name)

        for arch, peer in (("x64", "x86"), ("x86", "x64")):
            subprocess.run([*commands[arch], "--peer", root / peer / "assets"], cwd=builds[arch],
                           timeout=90, check=True)
            print(f"{arch} loaded the {peer} files with both readers", flush=True)


if __name__ == "__main__":
    main()
