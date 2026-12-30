"""Validate a release tag and package one Windows Release build."""
import argparse
import hashlib
from pathlib import Path
import posixpath
import re
import tempfile
import zipfile

ROOT = Path(__file__).resolve().parents[1]


def version():
    value = (ROOT / "VERSION").read_text(encoding="utf-8").strip()
    if not re.fullmatch(r"[1-9][0-9]*\.[0-9]{2}", value):
        raise ValueError("VERSION must have the form 10.00")
    if int(value.split(".")[0]) > 65535:
        raise ValueError("VERSION major exceeds the Windows version-resource limit")
    return value


def check_build(build_dir, value):
    cache = build_dir / "CMakeCache.txt"
    if not cache.is_file():
        # Release binaries can also be staged without the build tree.
        return
    settings = {}
    for line in cache.read_text(encoding="utf-8").splitlines():
        if line and not line.startswith(("//", "#")) and "=" in line:
            key, setting = line.split("=", 1)
            settings[key.split(":", 1)[0]] = setting
    if settings.get("CMAKE_PROJECT_VERSION") != value:
        raise ValueError(f"Reconfigure {build_dir} for VERSION {value}")
    if settings.get("MIKUDANCESTUDIO_DIAG", "").upper() not in {"0", "OFF", "NO", "FALSE"}:
        raise ValueError("Release requires MIKUDANCESTUDIO_DIAG=OFF")
    if settings.get("MIKUDANCESTUDIO_EMBED_MME", "").upper() not in {"1", "ON", "YES", "TRUE"}:
        raise ValueError("Release requires MIKUDANCESTUDIO_EMBED_MME=ON")


def read_document(source, member, destinations):
    # Resolve links relative to the source first. RELEASES.md moves to the ZIP root.
    def archive_link(match):
        target = (source.parent / match[0]).resolve()
        if target in destinations:
            return posixpath.relpath(destinations[target], posixpath.dirname(member) or ".")
        path = target.relative_to(ROOT).as_posix()
        return f"https://github.com/jstzwj/MikuDanceStudio/blob/main/{path}"

    text = source.read_bytes().decode("utf-8")
    return re.sub(r"(?<=\]\()(?![a-zA-Z]+:|#)[^()#\n]+(?=\))", archive_link, text).encode("utf-8")


def package(build_dir, arch, output):
    value = version()
    check_build(build_dir, value)
    release = build_dir / "Release"
    files = {
        "MikuDanceStudio.exe": release / "MikuDanceStudio.exe",
        "Data/MMDxShow.dll": release / "MMDxShow.dll",
        "LICENSE": ROOT / "LICENSE",
        "README.md": ROOT / "README.md",
        "VERSION": ROOT / "VERSION",
        "RELEASES.md": ROOT / "docs/RELEASES.md",
        "licenses/MikuMikuDance.txt": ROOT / "licenses/MikuMikuDance.txt",
        "res/README.md": ROOT / "res/README.md",
        "licenses/Bullet.txt": ROOT / "recipes/bullet275/LICENSE.txt",
    }
    destinations = {source.resolve(): name for name, source in files.items()}
    contents = {}
    for name, source in files.items():
        if source.suffix == ".md":
            contents[name] = read_document(source, name, destinations)
        else:
            contents[name] = source.read_bytes()
    expected = {"x86": 0x14C, "x64": 0x8664}[arch]
    for name in ("MikuDanceStudio.exe", "Data/MMDxShow.dll"):
        data = contents[name]
        offset = int.from_bytes(data[0x3C:0x40], "little")
        machine = int.from_bytes(data[offset + 4:offset + 6], "little")
        if (data[:2] != b"MZ" or offset < 64 or data[offset:offset + 4] != b"PE\0\0"
                or machine != expected):
            raise ValueError(f"Wrong PE architecture or invalid header: {files[name]}")

    output.mkdir(parents=True, exist_ok=True)
    stem = f"MikuDanceStudio-v{value}-windows-{arch}"
    archive = output / f"{stem}.zip"
    members = {f"{stem}/{name}": data for name, data in contents.items()}
    with tempfile.TemporaryDirectory(dir=output) as staging:
        staged = Path(staging) / archive.name
        with zipfile.ZipFile(staged, "w") as bundle:
            for name, data in members.items():
                # ZipInfo uses a fixed timestamp independent of checkout and build times.
                bundle.writestr(zipfile.ZipInfo(name), data, compress_type=zipfile.ZIP_DEFLATED)
        with zipfile.ZipFile(staged) as bundle:
            if bundle.namelist() != list(members):
                raise ValueError("Unexpected release archive contents")
            for name, data in members.items():
                if bundle.read(name) != data:
                    raise ValueError(f"Release archive mismatch: {name}")
        digest = hashlib.sha256(staged.read_bytes()).hexdigest()
        checksum = staged.with_suffix(".zip.sha256")
        checksum.write_text(f"{digest}  {archive.name}\n", encoding="ascii", newline="\n")
        # Publish the ZIP last. Windows can refuse to replace an archive held open.
        sidecar = archive.with_suffix(".zip.sha256")
        previous = sidecar.read_bytes() if sidecar.exists() else None
        checksum.replace(sidecar)
        try:
            staged.replace(archive)
        except OSError:
            if previous is None:
                sidecar.unlink()
            else:
                checksum.write_bytes(previous)
                checksum.replace(sidecar)
            raise
    print(archive)


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--tag", help="Require this exact vMAJOR.MINOR tag to match VERSION")
    parser.add_argument("--build-dir", type=Path)
    parser.add_argument("--arch", choices=("x86", "x64"))
    parser.add_argument("--output", type=Path, default=ROOT / "out/release")
    args = parser.parse_args()
    value = version()
    if args.tag is not None and args.tag != f"v{value}":
        parser.error(f"Tag {args.tag!r} does not match VERSION (v{value})")
    if args.build_dir:
        if not args.arch:
            parser.error("--build-dir requires --arch")
        package(args.build_dir, args.arch, args.output)
    else:
        print(value)


if __name__ == "__main__":
    main()
