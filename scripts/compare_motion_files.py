"""Compare motion exports across architectures, then load each set in the other build."""

import argparse
from pathlib import Path
import subprocess
import tempfile

from native_comparison import compare, native_command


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

        files = ["model.vmd", "camera.vmd", "tracks.vmd", "port.vpd", "enhanced.pmd",
                 "480.txt", "544.txt", "672.txt", "960.txt", "1024.txt", "1536.txt"]
        for name in files:
            compare(root / "x64" / "assets" / name, root / "x86" / "assets" / name)

        for arch, peer in (("x64", "x86"), ("x86", "x64")):
            subprocess.run([*commands[arch], "--peer", root / peer / "assets"], cwd=builds[arch],
                           timeout=90, check=True)
            print(f"{arch} loaded the {peer} files with both readers", flush=True)


if __name__ == "__main__":
    main()
