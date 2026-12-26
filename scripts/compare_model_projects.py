"""Exchange mixed PMD/PMX scenes and legacy PMMs between Release architectures."""

import argparse
from pathlib import Path
import subprocess
import tempfile

from compare_project_saves import difference
from native_comparison import compare, native_command


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--x64", type=Path, required=True)
    parser.add_argument("--x86", type=Path, required=True)
    parser.add_argument("--config", default="Release")
    args = parser.parse_args()
    builds = {"x64": args.x64.resolve(), "x86": args.x86.resolve()}
    commands = {arch: native_command(build, args.config, arch, "project_roundtrip_native")
                for arch, build in builds.items()}
    with tempfile.TemporaryDirectory(prefix="mds-models-") as tmp:
        root = Path(tmp)
        for arch, command in commands.items():
            subprocess.run([*command, "--export-projects", root / arch], cwd=builds[arch],
                           timeout=180, check=True)
            project = root / arch / "mixed"
            diff = difference(project / "original/models.pmm", project / "port/models.pmm")
            if diff:
                raise ValueError(f"{arch} mixed project differs from MMD: {diff}")
            print(f"{arch} mixed project matches MMD", flush=True)
        for name in ("complex.pmx", "second.pmd"):
            compare(root / "x64/assets" / name, root / "x86/assets" / name)
        for arch, peer in (("x64", "x86"), ("x86", "x64")):
            subprocess.run([*commands[arch], "--peer-projects", root / peer], cwd=builds[arch],
                           timeout=180, check=True)
            print(f"{arch} loaded {peer} legacy and mixed projects from both writers", flush=True)


if __name__ == "__main__":
    main()
