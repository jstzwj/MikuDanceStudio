"""Compare PMDs edited by both builds and reopen them in the opposite architecture."""

import argparse
from pathlib import Path
import subprocess
import tempfile

from native_comparison import compare, native_command


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--x64", type=Path, required=True)
    parser.add_argument("--x86", type=Path, required=True)
    parser.add_argument("--config", default="Release")
    args = parser.parse_args()
    builds = {"x64": args.x64.resolve(), "x86": args.x86.resolve()}
    commands = {arch: native_command(build, args.config, arch, "enhanced_model_native")
                for arch, build in builds.items()}
    with tempfile.TemporaryDirectory(prefix="mds-enhanced-") as tmp:
        root = Path(tmp)
        for arch, command in commands.items():
            subprocess.run([*command, "--export", root / arch], cwd=builds[arch],
                           timeout=180, check=True)
        for name in ("original.pmd", "port.pmd"):
            compare(root / "x64" / name, root / "x86" / name)
        for arch, peer in (("x64", "x86"), ("x86", "x64")):
            subprocess.run([*commands[arch], "--peer", root / peer], cwd=builds[arch],
                           timeout=180, check=True)
            print(f"{arch} read both {peer} PMDs with the opposite reader", flush=True)


if __name__ == "__main__":
    main()
