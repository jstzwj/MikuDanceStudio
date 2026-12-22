"""Compare MMEffect.ini after the original and embedded settings menu commands."""

import os
from pathlib import Path
import shutil
import subprocess
import sys
import tempfile


CASES = {
    "missing file": None,
    "empty file": b"",
    "missing section": b"[Other]\ncustom = abc\n",
    "missing key": b"[System]\nFoo=x\n[System]\nBar=y\n",
    "later key": b"[System]\n[Other]\n[System]\nEMMAutoSave=true\n",
    "duplicate keys": (b"; comment\r\n[System]\r\nEMMAutoSave = false # comment\r\n"
                       b"EMMAutoSave=true\r\n[System]\nEMMAutoSave=false"),
    "validation": b"[System]\nSkipValidation=true\nEMMAutoSave=true\nSkipValidation=false\n",
    "case and bytes": (b"[system]\na=\x82\xa0\n[System]\nemmautosave=false\n"
                       b"EMMAutoSave=TRUE\nUnknown=\tfirst=second; discard\nEmpty=\n"),
}


def compare(host, dll):
    env = dict(os.environ, PATH=str(host.parent) + os.pathsep + os.environ["PATH"])
    with tempfile.TemporaryDirectory(prefix="mme-settings-") as directory:
        exe = shutil.copy2(host, directory)
        ini = Path(directory) / "MMEffect.ini"
        auto_save = Path(directory) / "auto-save.ini"
        for name, source in CASES.items():
            results = []
            for args in ([dll], []):
                auto_save.unlink(missing_ok=True)
                ini.unlink(missing_ok=True)
                if source is not None:
                    ini.write_bytes(source)
                run = subprocess.run([exe, "--settings", directory, *args], cwd=directory,
                                     env=env, timeout=20)
                if run.returncode:
                    return run.returncode
                results.append((auto_save.read_bytes(), ini.read_bytes()))
            previous = source
            for option, original, embedded in zip(("EMMAutoSave", "SkipValidation"), *results):
                if original == previous or embedded != original:
                    raise AssertionError(f"{name}/{option}: original {original!r}, embedded {embedded!r}")
                print(f"{name}/{option}: {len(original)} bytes matched")
                previous = original
    return 0


if __name__ == "__main__":
    sys.exit(compare(*(Path(p).resolve() for p in sys.argv[1:])))
